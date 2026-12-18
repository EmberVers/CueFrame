#include "board_pur.h"
#include <bcrypt.h>
// SDK 26100 exposes signatures using this alias even when the Win10 target hides its typedef.
#if defined(NTDDI_WIN11_ZN) && NTDDI_VERSION < NTDDI_WIN11_ZN
using sqlite3_filename = const char*;
#endif
#include <winsqlite/winsqlite3.h>
#include <bit>
#include <charconv>
#include <numbers>

namespace cf::board {
namespace {
// PureRef 2.1 container and Qt serialization notes:
// https://github.com/achrllrogia45/LazyRef/blob/main/docs/FORMAT.md
// https://github.com/Vacyyyy/pur-2-file-format/blob/main/FORMAT.md
constexpr size_t MiB = 1024 * 1024, maxImage = 64 * MiB, maxBytes = 512 * MiB, maxItems = 4096;
constexpr auto invalid = "PureRef 画板数据不完整或格式不受支持";
constexpr auto limit = "PureRef 画板过大或结构过于复杂";

void require(bool ok, const char* reason = invalid) {
    if (!ok)
        throw std::runtime_error(reason);
}

struct Reader {
    std::string_view data;
    std::string_view take(size_t n) {
        require(n <= data.size());
        auto part = data.substr(0, n);
        data.remove_prefix(n);
        return part;
    }
    uint64_t number(size_t length = 4) {
        uint64_t result = 0;
        for (unsigned char b : take(length))
            result = (result << 8) | b;
        return result;
    }
    double real() {
        auto n = std::bit_cast<double>(number(8));
        require(std::isfinite(n));
        return n;
    }
    string ascii() {
        auto len = number();
        require(len <= 128 && len % 2 == 0);
        string out;
        while (len) {
            auto c = number(2);
            require(c < 128);
            out += char(c);
            len -= 2;
        }
        return out;
    }
};

string database(const fs::path& path) {
    auto file = readFile(path, maxBytes + maxImage);
    require(!file.empty(), "无法读取 PureRef 画板，文件为空或超过 576 MB");
    Reader input{file};
    require(input.ascii() == "2.1", "仅支持 PureRef 2.1 格式，请在 PureRef 中另存为新版画板");
    input.take(4);
    auto length = input.number(8);
    input.ascii(); // Writer version, independent of the file format.
    auto expected = input.ascii();
    require(expected.size() == 32 && length >= 512 && length <= file.size());
    // Legacy checksum is part of the file format, not a source of trust.
    BYTE digest[16]{};
    require(BCryptHash(BCRYPT_MD5_ALG_HANDLE, nullptr, 0,
                       reinterpret_cast<PUCHAR>(file.data() + file.size() - input.data.size()),
                       ULONG(input.data.size()), digest, sizeof(digest)) == 0,
            "无法校验 PureRef 画板");
    constexpr std::string_view digits = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(digest); ++i)
        require(expected[2 * i] == digits[digest[i] >> 4] && expected[2 * i + 1] == digits[digest[i] & 15],
                "PureRef 画板校验失败，文件可能已损坏");
    auto thumbnail = input.number();
    if (thumbnail != UINT32_MAX)
        input.take(thumbnail);
    require(input.data.size() == length);
    const auto prefix = file.size() - length;
    require(prefix <= length);
    // The thumbnail occupies the first pages. Their original bytes are at EOF.
    std::memcpy(file.data(), file.data() + length, prefix);
    file.resize(length);
    require(file.compare(0, 16, "SQLite format 3\0", 16) == 0 &&
            Reader{std::string_view(file).substr(68)}.number() == 0x3812c3fe);
    return file;
}

// Resolve newer APIs only for imports so older Windows can still launch CueFrame.
template <class F> F sqliteApi(const char* name) {
    auto fn = GetProcAddress(GetModuleHandleW(L"winsqlite3.dll"), name);
    require(fn != nullptr, "此系统缺少只读导入组件，请更新 Windows 后重试");
    return std::bit_cast<F>(fn);
}

using Database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
Database open(string& data, int& budget) {
    auto load = sqliteApi<decltype(&sqlite3_deserialize)>("sqlite3_deserialize");
    sqlite3* raw = nullptr;
    auto rc =
        sqlite3_open_v2(":memory:", &raw, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_MEMORY, nullptr);
    Database db(raw, sqlite3_close);
    require(rc == SQLITE_OK);
    sqlite3_limit(raw, SQLITE_LIMIT_ATTACHED, 0);
    sqlite3_limit(raw, SQLITE_LIMIT_LENGTH, int(maxImage + MiB));
    sqlite3_limit(raw, SQLITE_LIMIT_EXPR_DEPTH, 64);
    sqlite3_limit(raw, SQLITE_LIMIT_SQL_LENGTH, 65536);
    sqlite3_limit(raw, SQLITE_LIMIT_VDBE_OP, 32768);
    sqlite3_db_config(raw, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr);
    constexpr int trustedSchema = 1017; // SQLITE_DBCONFIG_TRUSTED_SCHEMA, missing from Win10 SDK targets.
    sqlite3_db_config(raw, trustedSchema, 0, nullptr);
    require(sqlite3_exec(raw, "PRAGMA temp_store=MEMORY;PRAGMA query_only=ON", nullptr, nullptr, nullptr) ==
            SQLITE_OK);
    auto n = sqlite3_int64(data.size());
    require(load(raw, "main", reinterpret_cast<unsigned char*>(data.data()), n, n, SQLITE_DESERIALIZE_READONLY) ==
            SQLITE_OK);
    sqlite3_progress_handler(
        raw, 1000, [](void* counter) -> int { return --*static_cast<int*>(counter) <= 0; }, &budget);
    require(sqlite3_set_authorizer(
                raw,
                [](void*, int action, const char*, const char*, const char*, const char* via) -> int {
                    return !via && (action == SQLITE_SELECT || action == SQLITE_READ) ? SQLITE_OK : SQLITE_DENY;
                },
                nullptr) == SQLITE_OK);
    return db;
}

struct Query {
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt{nullptr, sqlite3_finalize};
    Query(sqlite3* db, const char* sql) {
        sqlite3_stmt* raw = nullptr;
        auto prepare = sqliteApi<decltype(&sqlite3_prepare_v3)>("sqlite3_prepare_v3");
        auto rc = prepare(db, sql, -1, SQLITE_PREPARE_NO_VTAB, &raw, nullptr);
        stmt.reset(raw);
        require(rc == SQLITE_OK);
    }
    bool row() {
        auto rc = sqlite3_step(stmt.get());
        require(rc == SQLITE_ROW || rc == SQLITE_DONE,
                rc == SQLITE_INTERRUPT || rc == SQLITE_TOOBIG ? limit : invalid);
        return rc == SQLITE_ROW;
    }
    bool defined(int col) const { return sqlite3_column_type(stmt.get(), col) != SQLITE_NULL; }
    int64_t id(int col) const { return sqlite3_column_int64(stmt.get(), col); }
    double real(int col) const {
        auto v = sqlite3_column_double(stmt.get(), col);
        require(std::isfinite(v));
        return v;
    }
    std::string_view bytes(int col, size_t maximum) const {
        const auto data = static_cast<const char*>(sqlite3_column_blob(stmt.get(), col));
        size_t n = sqlite3_column_bytes(stmt.get(), col);
        require(n <= maximum, limit);
        return n && data ? std::string_view(data, n) : std::string_view{};
    }
    string variant(int col, unsigned type, size_t size) const {
        // Some writers store binary QVariant bytes as Unicode code points 0..255.
        const bool text = sqlite3_column_type(stmt.get(), col) == SQLITE_TEXT;
        auto raw = bytes(col, 256);
        string value;
        for (size_t i = 0; i < raw.size(); ++i) {
            auto c = static_cast<unsigned char>(raw[i]);
            if (text && c >= 128) {
                require((c == 194 || c == 195) && i + 1 < raw.size() && (raw[i + 1] & 0xc0) == 0x80);
                c = ((c & 3) << 6) | (raw[++i] & 63);
            }
            value += char(c);
        }
        require(value.size() == size + 5 && Reader{value}.number() == type && !value[4]);
        return value.substr(5);
    }
};

struct Mapping {
    double a = 1, b = 0, c = 0, d = 1, x = 0, y = 0;
    Mapping operator*(const Mapping& local) const {
        return {a * local.a + c * local.b, b * local.a + d * local.b,     a * local.c + c * local.d,
                b * local.c + d * local.d, x + a * local.x + c * local.y, y + b * local.x + d * local.y};
    }
    void place(PurItem& out, double w, double h) const {
        double dx = std::hypot(a, b), dy = std::hypot(c, d);
        out.w = w * dx;
        out.h = h * dy;
        out.x = x + (a * w + c * h - out.w) / 2;
        out.y = y + (b * w + d * h - out.h) / 2;
        require(out.w > 0 && out.w <= 1e7 && out.h > 0 && out.h <= 1e7 && std::abs(out.x) <= 1e8 &&
                    std::abs(out.y) <= 1e8,
                limit);
        out.flipY = a * d - b * c < 0;
        out.flipX = out.flipY && a < 0;
        if (out.flipX)
            out.flipY = false;
        out.angle = std::atan2(out.flipX ? -b : b, out.flipX ? -a : a) * 180 / std::numbers::pi;
    }
};
Mapping matrix(const Query& query, int column) {
    if (!query.defined(column))
        return {};
    auto value = query.variant(column, 80, 72);
    Reader row{value};
    double a = row.real(), b = row.real();
    require(row.real() == 0);
    double c = row.real(), d = row.real();
    require(row.real() == 0);
    double x = row.real(), y = row.real();
    require(row.real() == 1);
    return {a, b, c, d, x, y};
}

string extension(std::string_view bytes) {
    using namespace std::literals;
    if (bytes.size() < 12)
        return {};
    if (bytes.starts_with("\x89PNG\r\n\x1a\n"sv))
        return ".png";
    if (bytes.starts_with("\xff\xd8\xff"sv))
        return ".jpg";
    if (bytes.starts_with("GIF87a") || bytes.starts_with("GIF89a"))
        return ".gif";
    if (bytes.starts_with("BM"))
        return ".bmp";
    if (bytes.starts_with("RIFF") && bytes.substr(8, 4) == "WEBP")
        return ".webp";
    if (bytes.substr(4, 8) == "ftypavif" || bytes.substr(4, 8) == "ftypavis")
        return ".avif";
    if (bytes.starts_with("II*\0"sv) || bytes.starts_with("MM\0*"sv))
        return ".tif";
    return {};
}

string entity(std::string_view code) {
    if (code == "amp")
        return "&";
    if (code == "lt")
        return "<";
    if (code == "gt")
        return ">";
    if (code == "quot")
        return "\"";
    if (code == "apos")
        return "'";
    if (code == "nbsp")
        return " ";
    if (code.starts_with('#')) {
        code.remove_prefix(1);
        bool hex = code.starts_with('x') || code.starts_with('X');
        if (hex)
            code.remove_prefix(1);
        unsigned n = 0;
        const auto [end, error] = std::from_chars(code.data(), code.data() + code.size(), n, hex ? 16 : 10);
        if (error == std::errc{} && end == code.data() + code.size() && n && n <= 0x10ffff &&
            !(n >= 0xd800 && n <= 0xdfff)) {
            if (n < 0x10000)
                return utf8(wstring(1, wchar_t(n)));
            n -= 0x10000;
            return utf8(wstring{wchar_t(0xd800 + (n >> 10)), wchar_t(0xdc00 + (n & 1023))});
        }
    }
    return "&" + string(code) + ";";
}

// Parse the text in a Qt rich-text note without creating an HTML document or following links.
string note(std::string_view html) {
    if (auto pos = html.find("<body"); pos != html.npos)
        html.remove_prefix(pos);
    string text;
    while (!html.empty()) {
        if (html.front() == '<') {
            auto end = html.find('>');
            if (end == html.npos)
                break;
            auto tag = html.substr(1, end - 1);
            if ((tag == "p" || tag.starts_with("p ") || tag.starts_with("br") || tag == "div") && !text.empty())
                text += '\n';
            html.remove_prefix(end + 1);
        } else if (html.front() == '&' && html.substr(0, 14).find(';') != html.npos) {
            auto end = html.find(';');
            text += entity(html.substr(1, end - 1));
            html.remove_prefix(end + 1);
        } else {
            if (html.front() != '\n' && html.front() != '\r' && html.front())
                text += html.front();
            html.remove_prefix(1);
        }
    }
    return text;
}

struct Item {
    int64_t id, parent;
    double z;
    Mapping transform;
    int state = 0;
};

const Mapping& world(Item& node, std::map<int64_t, Item>& nodes, int depth = 0) {
    require(depth < 64 && node.state != 1, "PureRef 分组层级异常");
    if (!node.state) {
        node.state = 1;
        if (node.parent != -1) {
            auto parent = nodes.find(node.parent);
            require(parent != nodes.end());
            node.transform = world(parent->second, nodes, depth + 1) * node.transform;
        }
        node.state = 2;
    }
    return node.transform;
}
} // namespace

int importPur(const fs::path& path, const std::function<void(PurItem&&)>& accept) {
    auto bytes = database(path);
    int budget = 10000;
    auto db = open(bytes, budget);
    std::map<int64_t, Item> nodes;
    vector<Item*> order;
    Query items(db.get(), "SELECT id,parent,z,transform FROM items");
    while (items.row()) {
        require(nodes.size() < maxItems, limit);
        Item item{items.id(0), items.id(1), items.real(2), matrix(items, 3)};
        auto [it, added] = nodes.emplace(item.id, item);
        require(added);
        order.push_back(&it->second);
    }
    for (auto node : order)
        world(*node, nodes);
    std::stable_sort(order.begin(), order.end(), [](const Item* a, const Item* b) { return a->z < b->z; });

    // Keep only the current row's image bytes alive while traversing shared resources.
    Query content(db.get(),
                  R"(SELECT i.name,g.id,n.text,n.fixed_size,r.data,r.width,r.height,p.image_transform,p.playback_speed
        FROM items i
        LEFT JOIN items_groups g ON g.id=i.id
        LEFT JOIN items_notes n ON n.id=i.id
        LEFT JOIN items_images p ON p.id=i.id
        LEFT JOIN images r ON r.id=p.image AND r.source_type=1
        WHERE i.id=?1)");
    size_t total = 0;
    int skipped = 0;
    for (auto node : order) {
        auto stmt = content.stmt.get();
        require(sqlite3_reset(stmt) == SQLITE_OK && sqlite3_bind_int64(stmt, 1, node->id) == SQLITE_OK &&
                content.row());
        if (content.defined(1))
            continue; // Group geometry is flattened into descendants.
        PurItem item;
        item.name = content.bytes(0, 4096);
        auto transform = node->transform;
        if (content.defined(2)) {
            auto html = content.bytes(2, MiB);
            total += html.size();
            item.text = note(html);
            double w = 250, h = 80;
            if (content.defined(3)) {
                auto size = content.variant(3, 22, 16);
                Reader dim{size};
                double width = dim.real(), height = dim.real();
                if (width > 0)
                    w = width;
                if (height > 0)
                    h = height;
            }
            transform.place(item, w, h);
        } else if (content.defined(4)) {
            auto image = content.bytes(4, maxImage);
            total += image.size();
            require(total <= maxBytes, limit);
            item.extension = extension(image);
            if (!item.extension.empty()) {
                const double w = content.real(5), h = content.real(6);
                require(w > 0 && h > 0 && w * h <= 120000000, limit);
                transform = transform * matrix(content, 7);
                transform.place(item, w, h);
                auto speed = content.real(8);
                if (speed > 0)
                    item.speed = speed;
                item.bytes = image;
            }
        }
        require(total <= maxBytes, limit);
        if (item.bytes.empty() && item.text.empty()) {
            ++skipped;
            continue;
        }
        accept(std::move(item));
    }
    return skipped;
}
} // namespace cf::board

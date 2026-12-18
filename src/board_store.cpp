#include "board_store.h"
#include "storage.h"
#include "board_pur.h"
#include <bcrypt.h>
#include <miniz.h>
#include <set>

namespace cf::board {
namespace {
constexpr uint64_t gib = 1ull << 30;
constexpr uint64_t maxAsset = 16 * gib, maxBundle = 48 * gib;
constexpr auto invalid = "画板格式无效，未更改当前画板";
constexpr auto failed = "保存画板失败，请检查空间和文件权限";
bool plain(const fs::path& path) {
    const auto attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
}
fs::path folder(const fs::path& path) {
    fs::create_directories(path);
    if (!plain(path))
        throw std::runtime_error("无法访问画板文件夹");
    return path;
}
void require(bool value, const char* message = invalid) {
    if (!value)
        throw std::runtime_error(message);
}
void running(std::stop_token stop) {
    require(!stop.stop_requested(), "已取消");
}
struct File {
    FILE* f{};
    File(const fs::path& file, bool write = false) {
        require(!_wfopen_s(&f, file.c_str(), write ? L"w+bx" : L"rb") && f,
                write ? failed : "无法读取文件，请检查权限或重新定位");
    }
    void close() {
        if (f)
            require(!fclose(std::exchange(f, nullptr)), failed);
    }
    ~File() {
        if (f)
            fclose(f);
    }
};
struct Temp {
    fs::path file;
    ~Temp() {
        std::error_code ec;
        if (!file.empty())
            fs::remove(file, ec);
    }
};
struct Hash {
    BCRYPT_HASH_HANDLE value{};
    Hash() {
        check(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &value, nullptr, 0, nullptr, 0, 0), "无法计算素材摘要");
    }
    ~Hash() { BCryptDestroyHash(value); }
    void add(std::string_view bytes) {
        check(BCryptHashData(value, (PUCHAR)bytes.data(), ULONG(bytes.size()), 0), "无法计算素材摘要");
    }
    string finish() {
        unsigned char bytes[32];
        check(BCryptFinishHash(value, bytes, 32, 0), "无法计算素材摘要");
        constexpr char alphabet[] = "0123456789abcdef";
        string name;
        for (auto b : bytes) {
            name += alphabet[b >> 4];
            name += alphabet[b & 15];
        }
        return name;
    }
};
// The renderer receives basenames only. Importing a file snapshots its bytes,
// so deleting a recording or moving an external original cannot break an open board.
class Import {
    Temp tmp{home() / (wide(token()) + L".tmp")};
    File out{tmp.file, true};
    Hash hash;
    uint64_t written{};
    std::stop_token stop;

  public:
    explicit Import(std::stop_token token = {}) : stop(token) {}
    void append(std::string_view bytes) {
        running(stop);
        require((written += bytes.size()) <= maxAsset, "单个素材超过 16 GB");
        require(fwrite(bytes.data(), 1, bytes.size(), out.f) == bytes.size(), "无法写入画板素材");
        hash.add(bytes);
    }
    string finish(const string& suffix) {
        require(written && !mediaType(suffix).empty(), "素材为空或类型不支持");
        out.close();
        auto key = hash.finish() + suffix;
        const auto dest = media() / key;
        if (MoveFileExW(tmp.file.c_str(), dest.c_str(), MOVEFILE_WRITE_THROUGH))
            tmp.file.clear();
        else {
            require(plain(dest) && fs::file_size(dest) == written, "画板素材写入失败");
            fs::last_write_time(dest, fs::file_time_type::clock::now());
        }
        return key;
    }
};

bool safeEntry(const string& name) {
    if (name.empty() || name.size() > 512 || name[0] == '/' || name.find('\\') != string::npos ||
        name.find(':') != string::npos || name.find('\0') != string::npos)
        return false;
    for (const auto& part : fs::path(wide(name)))
        if (part == ".." || part == ".")
            return false;
    return true;
}
json parseBoard(const string& raw) {
    // Size alone does not bound recursion when a document contains deeply nested arrays.
    return json::parse(
        raw,
        [](int depth, json::parse_event_t, json&) {
            require(depth <= 48);
            return true;
        },
        false);
}
struct Reader {
    File file;
    mz_zip_archive zip{};
    std::map<string, mz_uint> index;
    explicit Reader(const fs::path& path) : file(path) {
        require(mz_zip_reader_init_cfile(&zip, file.f, fs::file_size(path), 0) != 0);
    }
    ~Reader() { mz_zip_reader_end(&zip); }
    void scan() {
        auto count = mz_zip_reader_get_num_files(&zip);
        require(count && count <= maxItems + 32);
        uint64_t total = 0;
        for (mz_uint i = 0; i < count; ++i) {
            mz_zip_archive_file_stat st{};
            require(mz_zip_reader_file_stat(&zip, i, &st) && !st.m_is_encrypted && st.m_uncomp_size <= maxAsset &&
                    (total += st.m_uncomp_size) <= maxBundle &&
                    mz_zip_reader_get_filename(&zip, i, nullptr, 0) == strlen(st.m_filename) + 1 &&
                    safeEntry(st.m_filename));
            if (!st.m_is_directory)
                require(index.emplace(st.m_filename, i).second);
        }
    }
    json manifest() {
        require(index.contains("board.json"));
        const auto i = index.at("board.json");
        mz_zip_archive_file_stat st{};
        require(mz_zip_reader_file_stat(&zip, i, &st) && st.m_uncomp_size && st.m_uncomp_size <= maxDocument);
        string raw(size_t(st.m_uncomp_size), 0);
        require(mz_zip_reader_extract_to_mem(&zip, i, raw.data(), raw.size(), 0) != 0);
        return parseBoard(raw);
    }
    string extract(const string& name, std::stop_token stop) {
        require(index.contains(name) && safeEntry(name));
        auto suffix = extension(wide(name));
        require(!mediaType(suffix).empty());
        struct Destination {
            Import sink;
            std::exception_ptr error;
        } dest{Import(stop)};
        auto write = [](void* opaque, mz_uint64, const void* bytes, size_t size) -> size_t {
            auto& target = *static_cast<Destination*>(opaque);
            try {
                target.sink.append(std::string_view(static_cast<const char*>(bytes), size));
                return size;
            } catch (...) {
                target.error = std::current_exception();
                return 0;
            }
        };
        auto ok = mz_zip_reader_extract_to_callback(&zip, index.at(name), write, &dest, 0);
        if (dest.error)
            std::rethrow_exception(dest.error);
        require(ok != 0, "画板内的素材损坏");
        return dest.sink.finish(suffix);
    }
};
struct Writer {
    File file;
    mz_zip_archive zip{};
    bool active = false;
    explicit Writer(const fs::path& path, bool large) : file(path, true) {
        require(mz_zip_writer_init_cfile(&zip, file.f, large ? MZ_ZIP_FLAG_WRITE_ZIP64 : 0) != 0, failed);
        active = true;
    }
    ~Writer() {
        if (active)
            mz_zip_writer_end(&zip);
    }
    void add(const string& entry, const fs::path& path, std::stop_token stop,
             const std::function<void(uint64_t)>& report) {
        File input(path);
        const auto expected = fs::file_size(path);
        struct Stream {
            FILE* file;
            std::stop_token stop;
            const std::function<void(uint64_t)>& report;
            uint64_t position{};
            std::exception_ptr error;
        } stream{input.f, stop, report};
        auto read = [](void* opaque, mz_uint64 offset, void* buffer, size_t bytes) -> size_t {
            auto& s = *static_cast<Stream*>(opaque);
            if (s.stop.stop_requested() || s.error || s.position != offset)
                return 0;
            auto count = fread(buffer, 1, bytes, s.file);
            s.position += count;
            try {
                if (count)
                    s.report(s.position);
            } catch (...) {
                s.error = std::current_exception();
                return 0;
            }
            return count;
        };
        const auto ok = mz_zip_writer_add_read_buf_callback(&zip, entry.c_str(), read, &stream, expected, nullptr,
                                                            nullptr, 0, MZ_NO_COMPRESSION, nullptr, 0, nullptr, 0);
        if (stream.error)
            std::rethrow_exception(stream.error);
        running(stop);
        require(ok && stream.position == expected && !ferror(input.f), failed);
    }
    void finish(const string& doc) {
        require(doc.size() <= maxDocument, "画板信息过大");
        require(mz_zip_writer_add_mem(&zip, "board.json", doc.data(), doc.size(), MZ_BEST_SPEED) &&
                    mz_zip_writer_finalize_archive(&zip),
                failed);
        active = false;
        require(mz_zip_writer_end(&zip) != 0, failed);
        file.close();
    }
};
string str(const json& j, const char* key) {
    return j.contains(key) && j[key].is_string() ? j[key].get<string>() : string{};
}
double num(const json& j, const char* key, double fallback) {
    return j.contains(key) && j[key].is_number() ? j[key].get<double>() : fallback;
}
json readOriginal(const json& j) {
    require(j.is_object() && j.contains("items") && j["items"].is_array() && j["items"].size() <= maxItems);
    auto doc = blank();
    auto& nodes = doc["nodes"];
    if (j.contains("regions") && j["regions"].is_array())
        for (const auto& region : j["regions"]) {
            require(region.is_object());
            nodes.push_back({{"type", "region"},
                             {"id", token()},
                             {"x", num(region, "x", 0)},
                             {"y", num(region, "y", 0)},
                             {"w", num(region, "w", 400)},
                             {"h", num(region, "h", 270)},
                             {"text", str(region, "title")},
                             {"color", str(region, "color")},
                             {"opacity", num(region, "opacity", 18)}});
        }
    for (const auto& row : j["items"]) {
        require(row.is_object());
        auto id = str(row, "uid");
        json node{{"id", id.empty() ? token() : id}, {"x", num(row, "x", 0)},
                  {"y", num(row, "y", 0)},           {"w", num(row, "width", 0)},
                  {"h", num(row, "height", 0)},      {"name", str(row, "name")},
                  {"group", str(row, "group")},      {"owner", str(row, "owner")},
                  {"tag", str(row, "tag")},          {"color", str(row, "tint")},
                  {"speed", num(row, "speed", 1)},   {"loop", !row.contains("loop") || row["loop"] != false}};
        if (!str(row, "note").empty()) {
            node["type"] = "note";
            node["text"] = row["note"];
        } else if (row.contains("link") && !row["link"].is_null() && row["link"] != false && row["link"] != "") {
            node["type"] = "link";
            node["url"] = row["link"].is_object() ? str(row["link"], "url") : str(row, "link");
            node["title"] = str(row["link"], "title");
        } else {
            node["type"] = "media";
            node["key"] = str(row, "source");
            if (node["key"] == "")
                node["key"] = str(row, "embedded");
            int a = 0, b = -1;
            if (row.contains("clip")) {
                const auto& clip = row["clip"];
                if (clip.is_array() && clip.size() == 2 && clip[0].is_number_integer() &&
                    clip[1].is_number_integer()) {
                    a = clip[0].get<int>();
                    b = clip[1].get<int>();
                } else if (clip.is_object()) {
                    a = int(num(clip, "first", num(clip, "start", 0)));
                    b = int(num(clip, "last", num(clip, "end", -1)));
                }
            }
            if (a >= 0 && b >= a && b < 100000000) {
                node["a"] = a + 1;
                node["b"] = b + 1;
                node["clip"] = true;
            } else
                a = 0;
            node["frame"] = a + num(row, "frame", 0) + 1;
        }
        nodes.push_back(std::move(node));
    }
    return doc;
}

json interchange(const json& doc) {
    auto items = json::array(), regions = json::array();
    for (const auto& n : doc.at("nodes")) {
        auto type = str(n, "type");
        if (type == "region") {
            regions.push_back({{"x", n["x"]},
                               {"y", n["y"]},
                               {"w", n["w"]},
                               {"h", n["h"]},
                               {"title", str(n, "text")},
                               {"color", str(n, "color")},
                               {"opacity", num(n, "opacity", 18)}});
            continue;
        }
        auto key = str(n, "key");
        const auto a = int(num(n, "a", 1)), b = int(num(n, "b", 0));
        json row{{"uid", n["id"]},
                 {"x", n["x"]},
                 {"y", n["y"]},
                 {"width", n["w"]},
                 {"height", n["h"]},
                 {"source", key},
                 {"embedded", type == "media"},
                 {"name", str(n, "name")},
                 {"owner", str(n, "owner")},
                 {"group", str(n, "group")},
                 {"tag", str(n, "tag")},
                 {"tint", str(n, "color")},
                 {"note", type == "note" ? str(n, "text") : ""},
                 {"frame", int(num(n, "frame", a)) - a},
                 {"speed", num(n, "speed", 1)},
                 {"loop", n.value("loop", true)}};
        if (type == "link")
            row["link"] = {{"url", str(n, "url")}, {"title", str(n, "title")}};
        if (type == "media" && n.value("clip", false) && a >= 1 && b >= a)
            row["clip"] = {{"first", a - 1}, {"last", b - 1}};
        items.push_back(std::move(row));
    }
    return {{"version", 5}, {"portable", true}, {"items", items}, {"regions", regions}, {"cueframe", doc}};
}
} // namespace

fs::path home() {
    return folder(data() / L"Boards");
}
fs::path media() {
    return folder(home() / L"Media");
}
fs::path exports() {
    return folder(home() / L"Exports");
}

Scratch::Scratch() : path(folder(home() / L"Jobs") / wide(token())) {
    require(fs::create_directory(path), "无法建立画板工作目录");
}
Scratch::~Scratch() {
    std::error_code ec;
    if (plain(path))
        fs::remove_all(path, ec);
}
string extension(const fs::path& path) {
    auto s = utf8(path.extension().native());
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return s;
}
string mediaType(const string& ext) {
    if (ext == ".gif")
        return "gif";
    for (auto* image : {".png", ".jpeg", ".jpg", ".bmp", ".webp", ".avif", ".tif", ".tiff"})
        if (ext == image)
            return "image";
    for (auto* video : {".mp4", ".m4v", ".mov", ".webm", ".mkv", ".avi", ".wmv", ".mpg", ".mpeg", ".flv", ".m2ts"})
        if (ext == video)
            return "video";
    return {};
}
bool isSource(const string& key) {
    return key.size() >= 68 && key.size() <= 69 && key.find_first_not_of("0123456789abcdef") == 64 &&
           !mediaType(key.substr(64)).empty();
}
fs::path source(const string& key) {
    require(isSource(key), "无效的素材标识");
    auto path = media() / key;
    require(plain(path) && fs::is_regular_file(path), "素材丢失，请重新定位");
    return path;
}
string ingest(const fs::path& file, std::stop_token stop) {
    auto suffix = extension(file);
    require(!mediaType(suffix).empty(), "不支持这种素材格式");
    require(file.is_absolute() && file.root_name().native().size() == 2 && plain(file) && fs::is_regular_file(file),
            "请选择本机文件");
    auto total = fs::file_size(file);
    require(total && total <= maxAsset, "素材为空或超过 16 GB");
    if (file.parent_path() == media() && isSource(utf8(file.filename().native())))
        return utf8(file.filename().native());
    Import dest(stop);
    std::ifstream input(file, std::ios::binary);
    vector<char> buffer(1024 * 1024);
    while (total) {
        auto size = min<uint64_t>(total, buffer.size());
        require(bool(input.read(buffer.data(), size)), "素材读取中断");
        dest.append({buffer.data(), size_t(size)});
        total -= size;
    }
    return dest.finish(suffix);
}
string ingestData(std::string_view bytes, const string& suffix) {
    require(bytes.size() <= 256 * 1024 * 1024, "单张图片过大");
    Import sink;
    sink.append(bytes);
    return sink.finish(suffix);
}
json asset(const string& key, string name) {
    require(isSource(key));
    return {{"key", key}, {"name", name}, {"kind", mediaType(key.substr(64))}, {"missing", !plain(media() / key)}};
}
json blank() {
    return {{"v", 1}, {"nodes", json::array()}};
}

void validate(const json& doc) {
    require(doc.is_object() && doc.value("v", 0) == 1 && doc.contains("nodes") && doc["nodes"].is_array());
    require(doc["nodes"].size() <= maxItems, "画板已达到 4096 个元素");
    std::set<string> ids;
    for (const auto& n : doc["nodes"]) {
        require(n.is_object());
        auto id = str(n, "id"), type = str(n, "type");
        require(!id.empty() && id.size() <= 128 && ids.insert(id).second);
        require(type == "media" || type == "note" || type == "region" || type == "link");
        for (auto prop : {"x", "y", "w", "h"})
            require(n.contains(prop) && n[prop].is_number() && std::abs(n[prop].get<double>()) <= 1e8);
        for (auto prop : {"a", "b", "frame", "in", "out"})
            require(!n.contains(prop) || n[prop].is_null() ||
                    (n[prop].is_number() && std::abs(n[prop].get<double>()) <= 1e8));
        if (type == "media")
            require(isSource(str(n, "key")) || n.value("missing", false));
    }
    require(doc.dump().size() <= maxDocument, "请减少画板中的文字或素材数量");
}

json load(const fs::path& file, std::stop_token stop) {
    require(file.is_absolute() && file.root_name().native().size() == 2 && plain(file) && fs::is_regular_file(file),
            "请选择本机画板");
    if (extension(file) == ".pur") {
        auto doc = blank();
        auto skips = importPur(file, [&](PurItem&& item) {
            running(stop);
            json n{{"id", token()},       {"x", item.x},         {"y", item.y},
                   {"w", item.w},         {"h", item.h},         {"angle", item.angle},
                   {"flipX", item.flipX}, {"flipY", item.flipY}, {"speed", item.speed}};
            if (!item.bytes.empty()) {
                n["type"] = "media";
                n["key"] = ingestData(item.bytes, item.extension);
                n["name"] = item.name;
            } else {
                n["type"] = "note";
                n["text"] = item.text;
            }
            doc["nodes"].push_back(std::move(n));
        });
        doc["skipped"] = skips;
        validate(doc);
        require(!doc["nodes"].empty(), "未找到可导入的嵌入图片或文字");
        return doc;
    }
    require(extension(file) == ".frameref" && fs::file_size(file) <= maxBundle);
    std::unique_ptr<Reader> archive;
    json stored;
    char magic[2]{};
    std::ifstream(file, std::ios::binary).read(magic, 2);
    if (magic[0] == 'P' && magic[1] == 'K') {
        archive = std::make_unique<Reader>(file);
        archive->scan();
        stored = archive->manifest();
    } else {
        stored = parseBoard(readFile(file, maxDocument));
    }
    require(stored.is_object());
    bool native = archive && stored.contains("cueframe");
    auto doc = stored.contains("cueframe") ? stored.at("cueframe") : readOriginal(stored);
    if (native)
        require(doc.is_object() && doc.value("v", 0) == 1, "请使用更新版本的 CueFrame 打开此画板");
    else
        doc["imported"] = true;
    require(doc.contains("nodes") && doc["nodes"].is_array() && doc["nodes"].size() <= maxItems);
    std::map<string, string> sources;
    for (auto& n : doc["nodes"]) {
        running(stop);
        if (str(n, "type") != "media")
            continue;
        auto entry = str(n, "key");
        // External paths in old boards are hints only. Never follow a path or
        // contact a URL supplied by an archive, even if it looks local.
        n.erase("key");
        if (!archive || !archive->index.contains(entry) || mediaType(extension(wide(entry))).empty()) {
            n["missing"] = true;
            if (str(n, "name").empty())
                n["name"] = utf8(fs::path(wide(entry)).filename().native());
            continue;
        }
        if (!sources.contains(entry))
            sources.emplace(entry, archive->extract(entry, stop));
        n["key"] = sources.at(entry);
        n.erase("missing");
    }
    validate(doc);
    return doc;
}

void pack(const fs::path& dest, const json& doc, std::stop_token stop, const std::function<void(int)>& progress) {
    validate(doc);
    require(extension(dest) == ".frameref" && dest.is_absolute() && plain(dest.parent_path()) &&
                (!fs::exists(dest) || (plain(dest) && fs::is_regular_file(dest))),
            "请选择 .frameref 保存位置");
    json local = doc;
    std::map<string, string> names;
    uint64_t bytes = 0;
    for (auto& n : local["nodes"]) {
        if (str(n, "type") != "media")
            continue;
        auto key = str(n, "key");
        require(isSource(key) && !n.value("missing", false), "请先重新定位或移除丢失的素材");
        if (!names.contains(key)) {
            auto file = source(key);
            bytes += fs::file_size(file);
            names.emplace(key, "media/" + std::to_string(names.size() + 1) + extension(file));
        }
        n["key"] = names.at(key);
    }
    auto manifest = interchange(local).dump();
    require(bytes + manifest.size() + 1024 * 1024 <= maxBundle, "画板总大小超过 48 GB");
    Temp tmp{dest.parent_path() / (wide(token()) + L".tmp")};
    Writer zip(tmp.file, bytes + manifest.size() >= 0xff000000ULL);
    uint64_t copied = 0;
    int last = -1;
    for (const auto& [key, name] : names) {
        running(stop);
        auto path = source(key);
        zip.add(name, path, stop, [&](uint64_t position) {
            const int percent = int((copied + position) * 99 / max<uint64_t>(1, bytes));
            if (progress && percent > last)
                progress(last = percent);
        });
        copied += fs::file_size(path);
    }
    zip.finish(manifest);
    {
        Reader verify(tmp.file);
        verify.scan();
        require(verify.index.size() == names.size() + 1 && verify.manifest().at("cueframe") == local, failed);
    }
    running(stop);
    require(MoveFileExW(tmp.file.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE,
            failed);
    tmp.file.clear();
}

void remember(const json& doc, const fs::path& original, bool dirty) {
    validate(doc);
    writeFile(home() / "session.json",
              json{{"doc", doc}, {"file", utf8(original.native())}, {"dirty", dirty}}.dump());
}
json restore() {
    auto file = home() / "session.json";
    if (!fs::exists(file))
        return {{"doc", blank()}, {"dirty", false}, {"file", ""}};
    auto j = parseBoard(readFile(file, maxDocument + 131072));
    require(j.is_object() && j.contains("doc"), "上次的草稿无法读取，请打开备份");
    validate(j.at("doc"));
    for (auto& n : j["doc"]["nodes"]) {
        const auto key = str(n, "key");
        if (str(n, "type") == "media" && isSource(key) && !plain(media() / key))
            n["missing"] = true;
    }
    return j;
}
void cleanup() {
    // Only age out this app's own cache names. Never inspect or delete an
    // imported original, a saved board, capture history, or the current draft.
    std::set<string> keep;
    auto session = restore();
    for (const auto& n : session["doc"]["nodes"])
        keep.insert(str(n, "key"));
    auto limit = fs::file_time_type::clock::now() - std::chrono::hours(7 * 24);
    const auto sources = media();
    for (auto dir : {exports(), sources})
        for (const auto& f : fs::directory_iterator(dir)) {
            auto name = utf8(f.path().filename().native());
            if (plain(f.path()) && f.is_regular_file() && !keep.contains(name) && f.last_write_time() < limit &&
                (dir == sources
                     ? isSource(name)
                     : validToken(utf8(f.path().stem().native())) && !mediaType(extension(f.path())).empty())) {
                std::error_code ec;
                fs::remove(f.path(), ec);
            }
        }
    const auto indexes = home() / "Index";
    if (plain(indexes) && fs::is_directory(indexes)) {
        for (const auto& f : fs::directory_iterator(indexes)) {
            auto key = utf8(f.path().stem().native());
            if (extension(f.path()) == ".json" && isSource(key) && !keep.contains(key) &&
                !fs::exists(sources / key) && plain(f.path()) && f.is_regular_file() && f.last_write_time() < limit) {
                std::error_code ec;
                fs::remove(f.path(), ec);
            }
        }
    }
}
} // namespace cf::board

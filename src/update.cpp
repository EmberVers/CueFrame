#include "update.h"
#include "version.h"
#include "package_files.h"
#include <bcrypt.h>
#include <miniz.h>

namespace cf::updates {
namespace {
constexpr size_t maxFile = 16 * 1024 * 1024;
constexpr size_t maxContents = 48 * 1024 * 1024;
constexpr auto exe = "plugin/bin/CueFrame.exe";
constexpr auto receipt = ".cueframe.json";
constexpr auto damaged = "更新包校验失败，已保留原版本";
fs::path home() {
    return data() / L"Updates";
}

bool plain(const fs::path& p) {
    auto flags = GetFileAttributesW(p.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_REPARSE_POINT);
}
fs::path location(const json& record) {
    auto version = record.value("version", "");
    auto id = record.value("id", "");
    if (!versionNumber(version) || !validToken(id))
        throw std::runtime_error(damaged);
    return home() / ("v" + version + "-" + id);
}
uint64_t fileVersion(const fs::path& path) {
    DWORD ignored{};
    auto count = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!count || count > 1024 * 1024)
        return 0;
    vector<BYTE> bytes(count);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length{};
    if (!GetFileVersionInfoW(path.c_str(), 0, count, bytes.data()) ||
        !VerQueryValueW(bytes.data(), L"\\", reinterpret_cast<void**>(&info), &length) || length < sizeof(*info) ||
        info->dwSignature != 0xfeef04bd || LOWORD(info->dwProductVersionLS))
        return 0;
    return (uint64_t(info->dwProductVersionMS) << 16) | HIWORD(info->dwProductVersionLS);
}
bool valid(const json& record) {
    const auto folder = location(record);
    if (!plain(home()) || !plain(folder))
        return false;
    for (auto name : packageFiles) {
        auto file = folder;
        for (const auto& part : fs::path(name)) {
            file /= part;
            if (!plain(file))
                return false;
        }
        auto bytes = readFile(file, maxFile);
        if (bytes.empty() || record.at("files").value(name, "") != sha256(bytes))
            return false;
    }
    auto plugin = readJson(folder / "plugin/plugin.json");
    auto version = record.at("version").get<string>();
    return plugin.value("name", "") == "cueframe" && plugin.value("version", "") == version &&
           fileVersion(folder / exe) == versionNumber(version);
}
struct Archive {
    mz_zip_archive reader{};
    explicit Archive(const string& block) {
        if (!mz_zip_reader_init_mem(&reader, block.data(), block.size(), 0))
            throw std::runtime_error(damaged);
    }
    ~Archive() { mz_zip_reader_end(&reader); }
};
struct Staging {
    fs::path dir;
    bool complete{};
    ~Staging() {
        // Only this transaction's fresh, private directory can be discarded.
        if (!complete && dir.parent_path() == home() && plain(dir)) {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    }
};

bool spawn(const fs::path& target, wstring line, bool relay, int& code, HANDLE* watch = nullptr) {
    STARTUPINFOW info{sizeof(info)};
    PROCESS_INFORMATION child{};
    HANDLE streams[3]{};
    struct Cleanup {
        HANDLE* streams;
        ~Cleanup() {
            for (int i = 0; i < 3; ++i)
                if (streams[i])
                    CloseHandle(streams[i]);
        }
    } cleanup{streams};
    if (relay) {
        // CLI output and Codex's stdio transport must survive a cold start
        // from an older shortcut or a previously installed plugin cache.
        int i = 0;
        for (auto id : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
            auto source = GetStdHandle(id);
            if (source && source != INVALID_HANDLE_VALUE &&
                !DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(), &streams[i], 0, TRUE,
                                 DUPLICATE_SAME_ACCESS))
                return false;
            ++i;
        }
        info.dwFlags = STARTF_USESTDHANDLES;
        info.hStdInput = streams[0];
        info.hStdOutput = streams[1];
        info.hStdError = streams[2];
    }
    if (!CreateProcessW(target.c_str(), line.data(), nullptr, nullptr, relay, relay ? CREATE_NO_WINDOW : 0, nullptr,
                        target.parent_path().c_str(), &info, &child))
        return false;
    CloseHandle(child.hThread);
    if (relay) {
        DWORD exitCode{};
        WaitForSingleObject(child.hProcess, INFINITE);
        code = GetExitCodeProcess(child.hProcess, &exitCode) ? int(exitCode) : 1;
    }
    if (watch)
        *watch = child.hProcess;
    else
        CloseHandle(child.hProcess);
    return true;
}
} // namespace

bool Development::preferred(std::string_view stable, std::string_view current) const {
    return enabled && versionNumber(candidate.version) > max(versionNumber(current), versionNumber(stable));
}

Development development() {
    Development result;
    try {
        const auto channel = home() / L"Development";
        const auto enabled = channel / L"enabled";
        if (!plain(data()) || !plain(home()) || !plain(channel) || !plain(enabled) || readFile(enabled, 1) != "1")
            return {};
        result.enabled = true;
        const auto index = channel / L"latest.json";
        if (!plain(index))
            return result;
        auto j = json::parse(readFile(index, 1024), nullptr, false);
        if (!j.is_object() || j.size() != 3 || !j["version"].is_string() || !j["sha256"].is_string() ||
            !j["size"].is_number_unsigned())
            return result;
        Release r{j["version"].get<string>(), j["sha256"].get<string>(), j["size"].get<size_t>()};
        if (!versionNumber(r.version) || r.hash.size() != 64 ||
            r.hash.find_first_not_of("0123456789abcdef") != string::npos || !r.bytes || r.bytes > maxFile)
            return result;
        // The manifest never supplies a filesystem path. Read only metadata on the UI timer.
        const auto zip = channel / (r.hash + ".zip");
        if (plain(zip) && fs::is_regular_file(zip) && fs::file_size(zip) == r.bytes)
            result.candidate = std::move(r);
    } catch (const std::exception&) {
        // A partial publish or inaccessible local folder must not break the public channel.
    }
    return result;
}

string localPackage(const Release& expected) {
    if (expected.version.empty() || development().candidate != expected)
        throw std::runtime_error("开发包已变更，请重新检查更新");
    auto bytes = readFile(home() / L"Development" / (expected.hash + ".zip"), maxFile);
    if (bytes.size() != expected.bytes || sha256(bytes) != expected.hash)
        throw std::runtime_error("开发包校验失败，已保留当前版本");
    return bytes;
}

string sha256(std::string_view bytes) {
    BYTE hash[32]{};
    if (bytes.size() > MAXDWORD ||
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
                   ULONG(bytes.size()), hash, sizeof(hash)) < 0)
        throw std::runtime_error("无法校验更新包");
    constexpr char digits[] = "0123456789abcdef";
    string out;
    for (auto b : hash) {
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}

fs::path stage(const Release& release, const string& zip, std::string_view current) {
    if (!versionNumber(current) || versionNumber(release.version) <= versionNumber(current))
        throw std::runtime_error("没有可安装的新版本");
    if (zip.empty() || zip.size() != release.bytes || zip.size() > maxFile || sha256(zip) != release.hash)
        throw std::runtime_error(damaged);
    Archive archive(zip);
    auto* reader = &archive.reader;
    const auto count = mz_zip_reader_get_num_files(reader);
    if (count != std::size(packageFiles))
        throw std::runtime_error("更新包内容与此版本不兼容，请从发布页手动更新");
    // No archive-provided path is ever used to write a file. Limit both the
    // compressed input and total output before allocating each entry.
    std::map<string, mz_uint> entries;
    size_t total = 0;
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(reader, i, &stat) || stat.m_is_directory || stat.m_is_encrypted ||
            !stat.m_is_supported || !stat.m_uncomp_size || stat.m_uncomp_size > maxFile ||
            mz_zip_reader_get_filename(reader, i, nullptr, 0) != strlen(stat.m_filename) + 1 ||
            !entries.emplace(stat.m_filename, i).second)
            throw std::runtime_error(damaged);
        total += size_t(stat.m_uncomp_size);
        if (total > maxContents)
            throw std::runtime_error(damaged);
    }
    for (auto name : packageFiles)
        if (!entries.contains(name))
            throw std::runtime_error(damaged);
    json record{{"version", release.version}, {"id", token()}, {"sha256", release.hash}};
    const auto folder = location(record);
    fs::create_directories(home());
    if (!plain(home()) || !fs::create_directory(folder))
        throw std::runtime_error("无法创建更新目录");
    Staging staging{folder};
    for (const auto name : packageFiles) {
        auto index = entries.at(name);
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(reader, index, &stat))
            throw std::runtime_error(damaged);
        string bytes(size_t(stat.m_uncomp_size), '\0');
        if (!mz_zip_reader_extract_to_mem(reader, index, bytes.data(), bytes.size(), 0))
            throw std::runtime_error(damaged);
        record["files"][name] = sha256(bytes);
        writeFile(folder / name, bytes);
    }
    if (!valid(record))
        throw std::runtime_error(damaged);
    writeFile(folder / receipt, record.dump());
    staging.complete = true;
    return folder / exe;
}

fs::path installed(std::string_view current) {
    try {
        const auto record = readJson(home() / "active.json");
        if (versionNumber(record.value("version", "")) > versionNumber(current) && valid(record))
            return location(record) / exe;
    } catch (const std::exception&) {
        // A missing or damaged side-by-side installation never blocks the original.
    }
    return {};
}

void activate(const fs::path& binary, std::string_view version) {
    const auto folder = binary.parent_path().parent_path().parent_path();
    if (folder.parent_path() != home())
        return;
    const auto record = readJson(folder / receipt);
    if (record.value("version", "") != version || binary != location(record) / exe || !valid(record))
        throw std::runtime_error(damaged);
    // This is the commit point. A download, process launch or failed WebView
    // startup alone must never switch future cold starts to the new version.
    LocalGuard lock(L"Local\\CueFrame.Update.Activate.1");
    const auto path = home() / "active.json";
    auto previous = readJson(path);
    if (versionNumber(previous.value("version", "")) > versionNumber(version) || previous == record)
        return;
    writeFile(path, record.dump());
}

HANDLE start(const fs::path& binary, bool asBubble) {
    const auto record = readJson(binary.parent_path().parent_path().parent_path() / receipt);
    if (versionNumber(record.value("version", "")) <= versionNumber(CUEFRAME_VERSION) ||
        binary != location(record) / exe || !valid(record))
        throw std::runtime_error(damaged);
    int code = 0;
    HANDLE child{};
    auto command = L"\"" + binary.wstring() + L"\"" + (asBubble ? L" --upgrade-bubble" : L" --upgrade");
    if (!spawn(binary, command, false, code, &child))
        throw std::runtime_error("无法启动新版，已保留当前窗口");
    return child;
}

static std::optional<int> forwardEntry(const fs::path& target, const wstring& mode, const wstring& line) {
    int code = 0;
    if (!target.empty() && spawn(target, line, mode == L"--mcp" || mode == L"--cli", code))
        return code;
    return {};
}
#ifdef CUEFRAME_CHECKS
int checkRelay(bool mcp) {
    // Only execute a byte-for-byte match of this checkout's own application.
    auto target = installed("0.1.0");
    const auto built = root().parent_path() / exe;
    if (target.empty() || !fs::is_regular_file(built) || readFile(target, maxFile) != readFile(built, maxFile))
        return 7;
    auto result =
        forwardEntry(target, mcp ? L"--mcp" : L"--cli", mcp ? L"CueFrame.exe --mcp" : L"CueFrame.exe --cli help");
    return result.value_or(8);
}
#endif
std::optional<int> forward(const wstring& mode) {
    try {
        if (!fs::exists(root().parent_path() / L".git"))
            return forwardEntry(installed(CUEFRAME_VERSION), mode, GetCommandLineW());
    } catch (const std::exception&) {
        // The local copy is still runnable if the update is unavailable.
    }
    return {};
}
} // namespace cf::updates

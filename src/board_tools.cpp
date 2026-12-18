#include "board_tools.h"
#include "update.h"
#include <miniz.h>
#include <winhttp.h>

namespace cf::board {
namespace {
constexpr auto damaged = "组件内容与官方版本不符，未安装";
constexpr auto occupied = "组件目录已存在其他文件，未覆盖";
constexpr auto failed = "无法写入组件，请检查磁盘空间和目录权限";
constexpr auto unavailable = "组件下载失败，请检查网络后重试";

struct File {
    const char* name;
    size_t bytes;
    const char* hash;
};
struct Asset {
    const wchar_t* host;
    const wchar_t* path;
    File file;
};
constexpr Asset video{L"github.com",
                      L"/GyanD/codexffmpeg/releases/download/9.1/ffmpeg-9.1-essentials_build.zip",
                      {"video.zip", 119467219, "b9bbbb3acece000cbeec994f856649354e52c773807841e78908374b24d658fd"}};
constexpr Asset links[]{
    {L"github.com",
     L"/yt-dlp/yt-dlp/releases/download/2026.12.12/yt-dlp.exe",
     {"yt-dlp.exe", 23676803, "4ecf269cf8d492df9a1e5c8b52658a2b531bb18cb7739045229707fa3d8c76b6"}},
    {L"raw.githubusercontent.com",
     L"/yt-dlp/yt-dlp/2026.12.12/LICENSE",
     {"LICENSE", 1211, "7e12e5df4bae12cb21581ba157ced20e1986a0508dd10d0e8a4ab9a4cf94e85c"}},
    {L"raw.githubusercontent.com",
     L"/yt-dlp/yt-dlp/2026.12.12/THIRD_PARTY_LICENSES.txt",
     {"THIRD_PARTY_LICENSES.txt", 245018, "510233b06ab5222b087d3384ac82ee3f369fde9991fb71e08175d88b72383584"}}};

void ensure(bool ok, const char* reason = unavailable) {
    if (!ok)
        throw std::runtime_error(reason);
}
void active(std::stop_token stop) {
    ensure(!stop.stop_requested(), "已取消");
}
struct InternetCloser {
    void operator()(HINTERNET h) const { WinHttpCloseHandle(h); }
};
using Internet = std::unique_ptr<void, InternetCloser>;

// The UI supplies only a component key. Never send credentials or follow arbitrary Location headers.
string download(const Asset& asset, std::stop_token stop, const std::function<void(int)>& progress) {
    active(stop);
    Internet session(WinHttpOpen(L"CueFrame/Windows", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                 WINHTTP_NO_PROXY_BYPASS, 0));
    ensure(session && WinHttpSetTimeouts(session.get(), 5000, 8000, 8000, 10000));
    // Keep slow transfers alive while data is arriving. A stalled read still times out in ten seconds.
    const auto until = GetTickCount64() + 60ULL * 60 * 1000;
    wstring host = asset.host, path = asset.path;
    for (int hop = 0; hop <= 1; ++hop) {
        active(stop);
        Internet conn(WinHttpConnect(session.get(), host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
        ensure(bool(conn));
        Internet request(WinHttpOpenRequest(conn.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
        DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        ensure(request &&
               WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)));
        ensure(
            WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(request.get(), nullptr));
        DWORD code{}, size = sizeof(code);
        ensure(WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                                   &code, &size, nullptr));
        if (host == L"github.com" && (code == 302 || code == 307)) {
            wchar_t location[8192]{};
            size = sizeof(location);
            ensure(WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_LOCATION, nullptr, location, &size, nullptr));
            std::wstring_view url(location);
            host.clear();
            for (auto cdn : {L"release-assets.githubusercontent.com", L"objects.githubusercontent.com"}) {
                const auto prefix = wstring(L"https://") + cdn + L"/";
                if (url.starts_with(prefix)) {
                    host = cdn;
                    path = url.substr(prefix.size() - 1);
                    break;
                }
            }
            ensure(!host.empty(), "组件下载地址不受信任");
            continue;
        }
        ensure(code == 200);
        const size_t expected = asset.file.bytes;
        DWORD length{};
        size = sizeof(length);
        if (WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                                &length, &size, nullptr))
            ensure(length == expected, damaged);
        string bytes;
        bytes.reserve(expected);
        std::array<char, 64 * 1024> block{};
        int last = -1;
        for (;;) {
            active(stop);
            ensure(GetTickCount64() < until, "组件下载超时，请重试");
            DWORD got{};
            ensure(WinHttpReadData(request.get(), block.data(), DWORD(block.size()), &got) != FALSE);
            if (!got)
                break;
            ensure(bytes.size() + got <= expected, damaged);
            bytes.append(block.data(), got);
            const int percent = int(bytes.size() * 85 / expected);
            if (progress && percent != last)
                progress(last = percent);
        }
        active(stop);
        ensure(bytes.size() == expected && updates::sha256(bytes) == asset.file.hash, damaged);
        return bytes;
    }
    throw std::runtime_error(unavailable);
}

struct Member {
    const char* source;
    File file;
};
constexpr Member videoFiles[]{
    {"ffmpeg-9.1-essentials_build/bin/ffmpeg.exe",
     {"ffmpeg.exe", 110590976, "ed8f66cb877087a96f5bbb40a2944f0e764f2ad8870d5cb647360d912e62bc07"}},
    {"ffmpeg-9.1-essentials_build/bin/ffprobe.exe",
     {"ffprobe.exe", 110374912, "df0199f606faa88e9ad192732a7c3987acfb647663534c297772e17730611a08"}},
    {"ffmpeg-9.1-essentials_build/LICENSE",
     {"LICENSE", 35147, "8ceb4b9ee5adedde47b31e975c1d90c73ad27b6b165a1dcd80c7c545eb65b903"}},
    {"ffmpeg-9.1-essentials_build/README.txt",
     {"README.txt", 43002, "693a04eb542211fceb84169b073578311c0fed751d716ff90806e0818c71e780"}}};

bool plain(const fs::path& path, bool directory) {
    auto flags = GetFileAttributesW(path.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_REPARSE_POINT) &&
           bool(flags & FILE_ATTRIBUTE_DIRECTORY) == directory;
}
struct Staging {
    fs::path dir;
    ~Staging() {
        if (!dir.empty() && plain(dir, true)) {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    }
};
struct Output {
    HANDLE file;
    std::stop_token stop;
    size_t remaining;
    ~Output() {
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
    }
    static size_t append(void* context, mz_uint64, const void* bytes, size_t n) {
        auto& out = *static_cast<Output*>(context);
        DWORD wrote{};
        if (out.stop.stop_requested() || n > out.remaining ||
            !WriteFile(out.file, bytes, DWORD(n), &wrote, nullptr) || wrote != n)
            return 0;
        out.remaining -= n;
        return n;
    }
};
struct Archive {
    mz_zip_archive zip{};
    ~Archive() { mz_zip_reader_end(&zip); }
};

void extract(const fs::path& dir, const string& zip, std::stop_token stop) {
    Archive archive;
    auto reader = &archive.zip;
    ensure(mz_zip_reader_init_mem(reader, zip.data(), zip.size(), 0) != 0, damaged);
    // The archive cannot choose either a destination or how many bytes will be written.
    for (const auto& entry : videoFiles) {
        active(stop);
        mz_uint32 index{};
        mz_zip_archive_file_stat stat{};
        ensure(mz_zip_reader_locate_file_v2(reader, entry.source, nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE, &index) &&
                   mz_zip_reader_file_stat(reader, index, &stat) && !stat.m_is_directory && !stat.m_is_encrypted &&
                   stat.m_is_supported && stat.m_uncomp_size == entry.file.bytes &&
                   entry.source == string(stat.m_filename),
               damaged);
        Output out{CreateFileW((dir / entry.file.name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL, nullptr),
                   stop, entry.file.bytes};
        ensure(out.file != INVALID_HANDLE_VALUE, failed);
        const bool complete = mz_zip_reader_extract_to_callback(reader, index, Output::append, &out, 0) != 0;
        active(stop);
        ensure(complete && !out.remaining, failed);
    }
}
bool intact(const fs::path& dir, bool isVideo, std::stop_token stop) {
    if (!plain(dir, true))
        return false;
    auto matches = [&](const auto& entry) {
        active(stop);
        auto file = dir / entry.file.name;
        return plain(file, false) && updates::sha256(readFile(file, entry.file.bytes)) == entry.file.hash;
    };
    return isVideo ? std::all_of(std::begin(videoFiles), std::end(videoFiles), matches)
                   : std::all_of(std::begin(links), std::end(links), matches);
}
} // namespace

bool verifiedTool(const fs::path& path) {
    // Managed binaries have pinned hashes. Recheck after replacement, and
    // avoid reading 200 MB again for every seek or import.
    const File* entry = nullptr;
    for (auto file : {&videoFiles[0].file, &videoFiles[1].file, &links[0].file})
        if (path.filename() == file->name)
            entry = file;
    if (!entry || !plain(path, false) || !plain(path.parent_path(), true) ||
        !plain(path.parent_path().parent_path(), true))
        return false;
    struct Guard {
        HANDLE value;
        ~Guard() {
            if (value != INVALID_HANDLE_VALUE)
                CloseHandle(value);
        }
    } handle{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    BY_HANDLE_FILE_INFORMATION f{};
    if (handle.value == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(handle.value, &f) ||
        (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || f.nFileSizeHigh || f.nFileSizeLow != entry->bytes)
        return false;
    using Stamp = std::array<DWORD, 5>;
    Stamp stamp{f.dwVolumeSerialNumber, f.nFileIndexHigh, f.nFileIndexLow, f.ftLastWriteTime.dwHighDateTime,
                f.ftLastWriteTime.dwLowDateTime};
    static std::mutex guard;
    static std::map<fs::path, Stamp> checked;
    std::lock_guard lock(guard);
    if (checked.contains(path) && checked.at(path) == stamp)
        return true;
    if (updates::sha256(readFile(path, entry->bytes)) != entry->hash)
        return false;
    checked[path] = stamp;
    return true;
}

void prepareTools(const string& kind, std::stop_token stop, const std::function<void(int)>& progress) {
    const bool isVideo = kind == "video";
    ensure(isVideo || kind == "links", "未知的媒体组件");
    active(stop);
    const auto root = data() / "Tools";
    const auto target = root / kind;
    const auto mutex = L"Local\\CueFrame.Tools." + wide(updates::sha256(utf8(target.native())));
    LocalGuard lock(mutex.c_str());
    active(stop);
    ensure(plain(root.parent_path(), true), occupied);
    fs::create_directory(root);
    ensure(plain(root, true), occupied);
    if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) {
        ensure(intact(target, isVideo, stop), occupied);
    } else {
        ensure(GetLastError() == ERROR_FILE_NOT_FOUND, occupied);
        const auto dir = root / token();
        ensure(fs::create_directory(dir), failed);
        Staging pending{dir};
        if (progress)
            progress(0);
        if (isVideo) {
            extract(dir, download(video, stop, progress), stop);
        } else {
            for (const auto& asset : links) {
                const bool primary = &asset == &links[0];
                auto bytes = download(asset, stop, primary ? progress : std::function<void(int)>{});
                active(stop);
                writeFile(dir / asset.file.name, bytes);
            }
        }
        if (progress)
            progress(95);
        active(stop);
        ensure(intact(dir, isVideo, stop), damaged);
        active(stop);
        // Same volume, no replace. A concurrently created directory always wins.
        ensure(MoveFileExW(dir.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE, failed);
        pending.dir.clear();
    }
    if (progress)
        progress(100);
}
} // namespace cf::board

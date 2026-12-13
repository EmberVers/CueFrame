#include "storage.h"
#include <regex>
namespace cf {
int64_t unixSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}
fs::path drafts() {
    auto p = data() / L"Drafts";
    fs::create_directories(p);
    return p;
}
static bool safe(const fs::path& file, const fs::path& parent) {
    static const std::wregex valid(LR"(CueFrame-\d{8}-\d{6}-[0-9a-f]{8}\.(mp4|png))");
    if (file.parent_path() != parent || !std::regex_match(file.filename().wstring(), valid))
        return false;
    DWORD mode = GetFileAttributesW(file.c_str());
    return mode != INVALID_FILE_ATTRIBUTES && !(mode & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
           !(GetFileAttributesW(parent.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT);
}
bool isClip(const fs::path& p) {
    return safe(p, clips());
}
bool isDraft(const fs::path& p) {
    return safe(p, drafts());
}
namespace {
struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    File(const fs::path& path, bool remove = false) {
        h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | (remove ? DELETE : 0),
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    }
    ~File() {
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    string identity() const {
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(h, &info) ||
            info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
            return {};
        char out[128];
        sprintf_s(out, "%08x-%08x%08x-%08x%08x-%08x%08x", info.dwVolumeSerialNumber, info.nFileIndexHigh,
                  info.nFileIndexLow, info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime,
                  info.nFileSizeHigh, info.nFileSizeLow);
        return out;
    }
    bool erase() {
        FILE_DISPOSITION_INFO deleteInfo{TRUE};
        return SetFileInformationByHandle(h, FileDispositionInfo, &deleteInfo, sizeof(deleteInfo)) != FALSE;
    }
};
bool validDays(int n) {
    return n == 1 || n == 3 || n == 7 || n == 14 || n == 30 || n == 90;
}
fs::path recordFor(const fs::path& file) {
    return data() / L"Retention" / (file.filename().wstring() + L".json");
}
constexpr auto mediaMutex = L"Local\\CueFrame.MediaIndex.1";
Retention readRecord(const fs::path& file, const string& key) {
    if (key.empty())
        return {};
    auto j = readJson(recordFor(file));
    if (!j.contains("expires") || !j.at("expires").is_number_integer() || !j.contains("key") || j.at("key") != key)
        return {};
    auto t = j.at("expires").get<int64_t>();
    return {t > 0 ? Life::expiring : Life::pinned, t, {}};
}
Retention snapshot(const fs::path& path, const string& key) {
    auto info = readRecord(path, key);
    if (!key.empty())
        info.revision = key + (info.life == Life::unmanaged ? ":legacy" : ":" + std::to_string(info.expires));
    return info;
}
void writeRetention(const fs::path& file, const string& key, bool pinned) {
    int64_t expires = pinned ? 0 : unixSeconds() + int64_t(retentionDays()) * 86400;
    writeFile(recordFor(file), json{{"key", key}, {"expires", expires}}.dump());
}
} // namespace
int retentionDays() {
    auto j = readJson(data() / L"storage.json");
    if (!j.contains("days") || !j["days"].is_number_integer())
        return 7;
    int n = j["days"].get<int>();
    return validDays(n) ? n : 7;
}
void retentionDays(int n) {
    if (!validDays(n))
        throw std::runtime_error("不支持的保留周期");
    writeFile(data() / L"storage.json", json{{"days", n}}.dump());
}
Retention lookup(const fs::path& file) {
    if (isDraft(file))
        return {Life::draft, 0, {}};
    if (!isClip(file))
        return {};
    return snapshot(file, File(file).identity());
}
fs::path keep(const fs::path& path, bool pinned) {
    LocalGuard guard(mediaMutex);
    auto file = path;
    if (isDraft(path)) {
        file = clips() / path.filename();
        if (!MoveFileExW(path.c_str(), file.c_str(), MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("无法保存素材。请暂停预览后再试");
    } else if (!isClip(path))
        throw std::runtime_error("素材已被移走");
    string key = File(file).identity();
    if (key.empty())
        throw std::runtime_error("无法确认文件状态，已保留原文件");
    try {
        writeRetention(file, key, pinned);
    } catch (...) {
        if (file != path)
            MoveFileExW(file.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH);
        throw;
    }
    return file;
}
void editSaved(const fs::path& file, const string& revision, SavedAction action) {
    LocalGuard guard(mediaMutex);
    if (!isClip(file) || revision.empty())
        throw std::runtime_error("素材已变动，请重新打开历史");
    // Match the exact file and retention state the user saw. Explicit actions
    // also work for old unindexed clips, but cleanup never adopts them.
    File target(file, action == SavedAction::erase);
    const auto key = target.identity();
    if (key.empty())
        throw std::runtime_error("素材正在使用，暂时无法修改");
    auto before = snapshot(file, key);
    if (before.revision != revision)
        throw std::runtime_error("素材已变动，请重新打开历史");
    if (action == SavedAction::erase) {
        if (!target.erase())
            throw std::runtime_error("无法删除素材，请关闭占用它的程序后重试");
        if (before.life != Life::unmanaged) {
            std::error_code ec;
            fs::remove(recordFor(file), ec);
        }
        return;
    }
    writeRetention(file, key, action == SavedAction::pin);
}
void discard(const fs::path& file) {
    LocalGuard guard(mediaMutex);
    if (!isDraft(file) || !File(file, true).erase())
        throw std::runtime_error("草稿仍在使用，请稍后重试");
}
int cleanExpired() {
    auto dir = data() / L"Retention";
    int removed = 0;
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || GetFileAttributesW(dir.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
        return 0;
    LocalGuard guard(mediaMutex);
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path item = it->path();
        if (item.extension() != L".json" || it->is_symlink(ec))
            continue;
        auto file = clips() / item.stem();
        if (!isClip(file))
            continue;
        File target(file, true);
        auto life = readRecord(file, target.identity());
        // Do not touch old, manually imported, renamed, edited, pinned or replaced files.
        if (life.life == Life::expiring && life.expires <= unixSeconds() && target.erase()) {
            ++removed;
            std::error_code ignored;
            fs::remove(item, ignored);
        }
    }
    return removed;
}
} // namespace cf

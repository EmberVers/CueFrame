#include "common.h"
#include <roapi.h>
#include "storage.h"
#include <mfapi.h>
#include <wincrypt.h>
namespace cf {
Tick now() {
    static const Tick frequency = []() {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return (t.QuadPart / frequency) * second + (t.QuadPart % frequency) * second / frequency;
}
string utf8(std::wstring_view s) {
    if (s.empty())
        return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), len, nullptr, nullptr);
    return out;
}
wstring wide(std::string_view s) {
    if (s.empty())
        return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), len);
    return out;
}
void check(HRESULT hr, const char* action) {
    if (FAILED(hr)) {
        char code[24]{};
        sprintf_s(code, " (0x%08X)", unsigned(hr));
        throw std::runtime_error(string(action) + code);
    }
}
string token() {
    GUID g{};
    check(CoCreateGuid(&g), "无法创建会话标识");
    char b[33];
    auto p = reinterpret_cast<BYTE*>(&g);
    for (int i = 0; i < 16; ++i)
        sprintf_s(b + i * 2, 3, "%02x", p[i]);
    return b;
}
bool validToken(const string& id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == string::npos;
}
fs::path executable() {
    wstring s(32768, L'\0');
    s.resize(GetModuleFileNameW(nullptr, s.data(), DWORD(s.size())));
    return fs::path(s);
}
fs::path root() {
    return executable().parent_path().parent_path();
}
static fs::path ensure(fs::path p) {
    fs::create_directories(p);
    return p;
}
static std::optional<fs::path> isolated;
void setTestRoot(const fs::path& p) {
    isolated = ensure(p);
}
fs::path data() {
    if (isolated)
        return *isolated;
    static fs::path home = []() {
        PWSTR p = nullptr;
        check(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p), "找不到本地应用数据目录");
        fs::path d(p);
        CoTaskMemFree(p);
        return ensure(d / L"CueFrame");
    }();
    return home;
}
fs::path clips() {
    return ensure(data() / L"Clips");
}
fs::path clipName(bool video) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t b[56];
    swprintf_s(b, L"CueFrame-%04d%02d%02d-%02d%02d%02d-", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
               st.wSecond);
    return drafts() / (wstring(b) + wide(token().substr(0, 8)) + (video ? L".mp4" : L".png"));
}
string readFile(const fs::path& path, size_t limit) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        return {};
    auto size = f.tellg();
    if (size < 0 || uint64_t(size) > limit)
        return {};
    string out(size_t(size), '\0');
    f.seekg(0);
    f.read(out.data(), size);
    return f ? out : string{};
}
void writeFile(const fs::path& path, std::string_view s) {
    fs::create_directories(path.parent_path());
    fs::path tmp = path;
    tmp += L"." + wide(token()) + L".tmp";
    std::ofstream f(tmp, std::ios::binary);
    f.write(s.data(), s.size());
    f.close();
    if (!f || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::error_code ec;
        fs::remove(tmp, ec);
        throw std::runtime_error("写入失败，请检查剩余空间和文件权限");
    }
}
json readJson(const fs::path& p) {
    auto j = json::parse(readFile(p), nullptr, false);
    return j.is_object() ? j : json::object();
}
string base64(std::string_view bytes) {
    DWORD n = 0;
    auto p = reinterpret_cast<const BYTE*>(bytes.data());
    DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    if (!CryptBinaryToStringA(p, DWORD(bytes.size()), flags, nullptr, &n) || !n)
        return {};
    string out(n, '\0');
    CryptBinaryToStringA(p, DWORD(bytes.size()), flags, out.data(), &n);
    out.resize(n);
    return out;
}
bool copyText(HWND h, const wstring& text) {
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!block)
        return false;
    void* p = GlobalLock(block);
    if (!p) {
        GlobalFree(block);
        return false;
    }
    memcpy(p, text.c_str(), bytes);
    GlobalUnlock(block);
    if (!OpenClipboard(h)) {
        GlobalFree(block);
        return false;
    }
    EmptyClipboard();
    bool ok = SetClipboardData(CF_UNICODETEXT, block) != nullptr;
    CloseClipboard();
    if (!ok)
        GlobalFree(block);
    return ok;
}
string message(const fs::path& p) {
    return (p.extension() == L".mp4" ? "请用视频理解工具结合画面、标注与声音，按时间顺序理解这段讲解。若有听不清或看"
                                       "不准的地方，请指明时间点。\n"
                                     : "请查看这张截图和其中的标注。\n") +
           utf8(p.native());
}
void reveal(const fs::path& p) {
    if (fs::is_directory(p)) {
        ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(p.c_str());
    if (pidl) {
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        ILFree(pidl);
    }
}
Settings Settings::parse(const json& j) {
    Settings s;
    try {
        s.fps = j.value("fps", s.fps);
        if (s.fps != 15 && s.fps != 30 && s.fps != 45 && s.fps != 60)
            s.fps = 30;
        s.maxEdge = j.value("maxEdge", s.maxEdge);
        if (s.maxEdge != 0 && s.maxEdge != 1280 && s.maxEdge != 1920 && s.maxEdge != 2560)
            s.maxEdge = 1920;
        s.gain = clamp(j.value("gain", s.gain), 0, 30);
        s.quality = clamp(j.value("quality", s.quality), 0, 2);
        s.systemVolume = clamp(j.value("systemVolume", s.systemVolume), 0, 100);
        s.mic = j.value("mic", s.mic);
        s.system = j.value("system", s.system);
        s.enhance = j.value("enhance", s.enhance);
        s.cursor = j.value("cursor", s.cursor);
        s.follow = j.value("follow", s.follow);
        s.device = j.value("device", s.device);
    } catch (const json::exception&) {
        return Settings{};
    }
    return s;
}
json Settings::serialize() const {
    return {{"fps", fps},
            {"maxEdge", maxEdge},
            {"gain", gain},
            {"quality", quality},
            {"systemVolume", systemVolume},
            {"mic", mic},
            {"system", system},
            {"enhance", enhance},
            {"cursor", cursor},
            {"follow", follow},
            {"device", device}};
}
LocalGuard::LocalGuard(const wchar_t* name) : lock(CreateMutexW(nullptr, FALSE, name)) {
    auto state = lock ? WaitForSingleObject(lock, 3000) : WAIT_FAILED;
    if (state != WAIT_OBJECT_0 && state != WAIT_ABANDONED) {
        if (lock)
            CloseHandle(lock);
        throw std::runtime_error("操作正在进行，请稍后重试");
    }
}
LocalGuard::~LocalGuard() {
    ReleaseMutex(lock);
    CloseHandle(lock);
}
Runtime::Runtime() {
    check(RoInitialize(RO_INIT_SINGLETHREADED), "启动桌面组件失败");
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&gdiplus, &input, nullptr) != Gdiplus::Ok)
        throw std::runtime_error("无法初始化画布");
    check(MFStartup(MF_VERSION), "无法启动系统媒体组件，请检查 Windows 媒体功能包");
}
Runtime::~Runtime() {
    MFShutdown();
    Gdiplus::GdiplusShutdown(gdiplus);
    RoUninitialize();
}
} // namespace cf

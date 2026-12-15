#pragma once
#include <windows.h>
#include <windowsx.h>
#include <objbase.h>
#include <wrl/client.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <json.hpp>
namespace cf {
namespace fs = std::filesystem;
using json = nlohmann::json;
using Microsoft::WRL::ComPtr;
using std::min, std::max, std::clamp;
using std::string, std::wstring, std::vector;
using Tick = long long;
inline constexpr Tick second = 10000000;
inline constexpr int rate = 48000;
inline int width(RECT r) {
    return r.right - r.left;
}
inline int height(RECT r) {
    return r.bottom - r.top;
}
inline RECT rect(int x, int y, int w, int h) {
    return {x, y, x + w, y + h};
}
inline RECT desktop() {
    return rect(GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN));
}
inline RECT workArea(RECT r) {
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &info);
    return info.rcWork;
}
Tick now();
string utf8(std::wstring_view value);
wstring wide(std::string_view value);
void check(HRESULT hr, const char* action);
string token();
bool validToken(const string& id);
fs::path executable();
fs::path root();
fs::path data();
fs::path clips();
fs::path clipName(bool video);
string readFile(const fs::path& path, size_t limit = 4 * 1024 * 1024);
void writeFile(const fs::path& path, std::string_view s);
json readJson(const fs::path& path);
string base64(std::string_view bytes);
string message(const fs::path& file);
void reveal(const fs::path& file);
inline constexpr std::array<int, 4> fpsChoices{15, 30, 45, 60};
inline constexpr std::array<int, 4> maxEdgeChoices{0, 1280, 1920, 2560};
struct Settings {
    int fps = 30, gain = 10, quality = 1, maxEdge = 1920, systemVolume = 36;
    bool mic = true, system = false, enhance = true, cursor = true, follow = true;
    string device;
    static Settings parse(const json& obj);
    json serialize() const;
};
class LocalGuard {
    HANDLE lock;

  public:
    explicit LocalGuard(const wchar_t* name);
    LocalGuard(const LocalGuard&) = delete;
    LocalGuard& operator=(const LocalGuard&) = delete;
    ~LocalGuard();
};
struct Runtime {
    ULONG_PTR gdiplus{};
    explicit Runtime();
    ~Runtime();
};
} // namespace cf

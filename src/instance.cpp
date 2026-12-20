#include "instance.h"
#include "plugin.h"
#include "version.h"
namespace cf {
namespace {
#ifdef CUEFRAME_CHECKS
constexpr auto gateName = L"Local\\CueFrame.Test.Startup.1";
constexpr auto className = L"CueFrame.Test.Window.1";
#else
constexpr auto gateName = L"Local\\CueFrame.Startup.1";
constexpr auto className = L"CueFrame.Window.1";
#endif
constexpr auto buildKey = L"CueFrame.Window.Version";
constexpr uint64_t firstStateIPC = (uint64_t(3) << 32) | (uint64_t(1) << 16);
struct Peer {
    HWND window{};
    DWORD pid{};
    uint64_t build{};
    bool modern{};
    bool alive() const {
        DWORD current = 0;
        return GetWindowThreadProcessId(window, &current) && current == pid;
    }
};
struct CloseHandleOnExit {
    void operator()(HANDLE h) const { CloseHandle(h); }
};
using Handle = std::unique_ptr<void, CloseHandleOnExit>;
static vector<BYTE> user(HANDLE process) {
    HANDLE raw{};
    if (!OpenProcessToken(process, TOKEN_QUERY, &raw))
        return {};
    Handle token(raw);
    DWORD bytes = 0;
    GetTokenInformation(raw, TokenUser, nullptr, 0, &bytes);
    vector<BYTE> buf(bytes);
    if (!bytes || !GetTokenInformation(raw, TokenUser, buf.data(), bytes, &bytes))
        return {};
    return buf;
}
static bool sameUser(HANDLE process) {
    auto a = user(GetCurrentProcess()), b = user(process);
    return !a.empty() && !b.empty() &&
           EqualSid(reinterpret_cast<TOKEN_USER*>(a.data())->User.Sid,
                    reinterpret_cast<TOKEN_USER*>(b.data())->User.Sid);
}
#ifndef CUEFRAME_CHECKS
static uint64_t legacyVersion(const fs::path& exe) {
    DWORD ignored{};
    auto n = GetFileVersionInfoSizeW(exe.c_str(), &ignored);
    if (n && n < 1024 * 1024) {
        vector<BYTE> bytes(n);
        VS_FIXEDFILEINFO* info = nullptr;
        UINT len = 0;
        if (GetFileVersionInfoW(exe.c_str(), 0, n, bytes.data()) &&
            VerQueryValueW(bytes.data(), L"\\", reinterpret_cast<void**>(&info), &len) && len >= sizeof(*info) &&
            info->dwSignature == 0xfeef04bd)
            return (uint64_t(info->dwProductVersionMS) << 32) | info->dwProductVersionLS;
    }
    // The first packaged build predates VERSIONINFO.
    auto manifest = readJson(exe.parent_path().parent_path() / L"plugin.json");
    return manifest.value("version", "") == "0.1.0" ? (1ULL << 32) : 0;
}
#endif
static Peer identify(HWND h) {
    wchar_t name[128]{};
    if (!GetClassNameW(h, name, 128))
        return {};
    const std::wstring_view cls(name);
    bool modern = cls == className;
#ifdef CUEFRAME_CHECKS
    if (!modern && cls != L"CueFrame.Test.Legacy")
        return {};
#else
    if (!modern && cls != L"CueFrame.Studio" && cls != L"CueFrame.Panel" && !cls.starts_with(L"CueFrame.Launcher."))
        return {};
#endif
    DWORD pid{};
    GetWindowThreadProcessId(h, &pid);
    if (!pid || pid == GetCurrentProcessId())
        return {};
    Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!proc || !sameUser(proc.get()))
        return {};
    wstring image(32768, L'\0');
    DWORD length = DWORD(image.size());
    if (!QueryFullProcessImageNameW(proc.get(), 0, image.data(), &length))
        return {};
    image.resize(length);
    fs::path exe(image);
    uint64_t build = reinterpret_cast<ULONG_PTR>(GetPropW(h, buildKey));
#ifdef CUEFRAME_CHECKS
    if (exe != executable())
        return {};
#else
    if (_wcsicmp(exe.filename().c_str(), L"CueFrame.exe"))
        return {};
    if (!modern) {
        if (readJson(exe.parent_path().parent_path() / L"plugin.json").value("name", "") != "cueframe")
            return {};
        build = legacyVersion(exe);
    }
#endif
    return build ? Peer{h, pid, build, modern} : Peer{};
}
static vector<Peer> peers() {
    vector<Peer> out;
    EnumWindows(
        [](HWND h, LPARAM param) -> BOOL {
            try {
                auto p = identify(h);
                if (p.window)
                    reinterpret_cast<vector<Peer>*>(param)->push_back(p);
            } catch (const std::exception&) {
                // An unrelated window may be leaving while its identity is checked.
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.build > b.build; });
    return out;
}
// Old launchers have no state IPC. A plain, full-desktop picker and a
// layered annotation surface are different. Never infer that a layered
// surface is idle: it may be recording, frozen, or have unsaved ink.
struct CaptureWindows {
    DWORD pid{};
    HWND canvas{}, tools{}, observerTools{};
};
static CaptureWindows surfaces(const Peer& peer) {
    CaptureWindows windows{peer.pid};
    EnumWindows(
        [](HWND h, LPARAM param) -> BOOL {
            auto& w = *reinterpret_cast<CaptureWindows*>(param);
            DWORD pid{};
            GetWindowThreadProcessId(h, &pid);
            if (pid != w.pid)
                return TRUE;
            wchar_t cls[64]{};
            if (!GetClassNameW(h, cls, 64))
                return TRUE;
            if (!wcscmp(cls, L"CueFrame.Observer") && GetWindow(h, GW_OWNER))
                w.observerTools = h;
            if (wcscmp(cls, L"CueFrame.InkSurface"))
                return TRUE;
            if (GetWindow(h, GW_OWNER))
                w.tools = h;
            else
                w.canvas = h;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&windows));
    return windows;
}
static bool cloaked(HWND h) {
    DWORD state{};
    return SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &state, sizeof(state))) && state;
}
static json describe(HWND h) {
    RECT bounds{};
    GetWindowRect(h, &bounds);
    json state = {{"visible", bool(IsWindowVisible(h))},
                  {"minimized", bool(IsIconic(h))},
                  {"cloaked", cloaked(h)},
                  {"onScreen", bool(MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL))},
                  {"width", width(bounds)},
                  {"height", height(bounds)}};
    // Visibility on the local desktop alone doesn't diagnose remote sessions.
    // Leave the field absent when the window manager can't answer.
    DWORD affinity{};
    if (GetWindowDisplayAffinity(h, &affinity))
        state["displayAffinity"] = affinity;
    return state;
}
static json describe(const Peer& p) {
    auto info = describe(p.window);
    auto exStyle = GetWindowLongPtrW(p.window, GWL_EXSTYLE);
    info["toolWindow"] = bool(exStyle & WS_EX_TOOLWINDOW) && !(exStyle & WS_EX_APPWINDOW);
    NOTIFYICONIDENTIFIER id{sizeof(id)};
    id.hWnd = p.window;
    id.uID = InstanceGate::trayId;
    RECT location{};
    info["trayIcon"] = SUCCEEDED(Shell_NotifyIconGetRect(&id, &location));
    const auto w = surfaces(p);
    info["state"] = "window";
    if (w.canvas) {
        info["state"] = (GetWindowLongPtrW(w.canvas, GWL_EXSTYLE) & WS_EX_LAYERED) ? "capture" : "selecting";
        info["canvas"] = describe(w.canvas);
        if (w.tools)
            info["toolbar"] = describe(w.tools);
    } else if (GetWindowLongPtrW(p.window, GWL_EXSTYLE) & WS_EX_TOPMOST)
        info["state"] = "bubble";
    // The owner knows whether the capture is waiting for input, paused or live.
    static constexpr const char* names[]{"unknown",   "launching", "window", "bubble", "selecting", "ready",
                                         "reviewing", "recording", "paused", "saving", "protected", "tray", "board"};
    static_assert(std::size(names) == InstanceGate::boardView + 1);
    DWORD_PTR state = 0;
    if (p.modern &&
        !SendMessageTimeoutW(p.window, InstanceGate::inspect, 0, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 400, &state))
        info["state"] = "unresponsive";
    else if (state > 0 && state < std::size(names))
        info["state"] = names[state];
    DWORD_PTR tools = 0;
    if (p.modern && info["state"] != "unresponsive" &&
        SendMessageTimeoutW(p.window, InstanceGate::inspect, 2, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 400,
                            &tools) &&
        (tools & InstanceGate::toolState)) {
        info["tools"] = {{"settings", bool(tools & InstanceGate::settingsVisible)},
                         {"history", bool(tools & InstanceGate::historyVisible)},
                         {"board", bool(tools & InstanceGate::boardVisible)}};
        if (tools & InstanceGate::linkState)
            info["linkRecognition"] = {{"hotkeyActive", bool(tools & InstanceGate::linkBound)},
                                       {"busy", bool(tools & InstanceGate::linkBusy)}};
        // The board can finish opening between the two messages. Keep the
        // idle state consistent with the newer visibility snapshot.
        if (state == InstanceGate::bubble || state == InstanceGate::boardView)
            info["state"] = (tools & InstanceGate::boardVisible) ? "board" : "bubble";
    }
    // Report the side capture separately so the primary state and shortcut
    // routing remain useful while a user demonstrates a recording.
    if (w.observerTools && p.modern && info["state"] != "unresponsive" &&
        SendMessageTimeoutW(p.window, InstanceGate::inspect, 1, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 400,
                            &state) &&
        state > 0 && state < std::size(names))
        info["observer"] = {{"state", names[state]}, {"toolbar", describe(w.observerTools)}};
    auto version = std::to_string(p.build >> 48) + "." + std::to_string((p.build >> 32) & 65535) + "." +
                   std::to_string((p.build >> 16) & 65535);
    if (p.build & 65535)
        version += "." + std::to_string(p.build & 65535);
    info["version"] = std::move(version);
    return info;
}
// This upgrade path is needed only for launchers predating state IPC.
// Raise the existing tool strip without touching the image or recorder.
static bool surfaceToolbar(const Peer& owner) {
    if (!owner.alive() || IsWindowVisible(owner.window))
        return false;
    auto w = surfaces(owner);
    RECT r{};
    if (!w.canvas || !w.tools || GetWindow(w.tools, GW_OWNER) != w.canvas || !IsWindowVisible(w.tools) ||
        !GetWindowRect(w.tools, &r) || width(r) < 2 || height(r) < 2)
        return false;
    POINT cursor{};
    if (!GetCursorPos(&cursor))
        return false;
    auto area = workArea(rect(cursor.x, cursor.y, 1, 1));
    int x = clamp<int>(cursor.x - width(r) / 2, area.left, max<LONG>(area.left, area.right - width(r)));
    int y = clamp<int>(cursor.y + 18, area.top, max<LONG>(area.top, area.bottom - height(r)));
    return SetWindowPos(w.tools, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS) != FALSE;
}
static void raiseWindow(const Peer& p) {
#ifndef CUEFRAME_CHECKS
    if (!p.alive() || !IsWindowVisible(p.window))
        return;
    if (IsIconic(p.window))
        ShowWindowAsync(p.window, SW_RESTORE);
    SetForegroundWindow(p.window);
#endif
}
static bool wake(const Peer& p, const string& ticket, bool asBubble, const fs::path& board = {}) {
    if (!p.alive())
        return false;
#ifndef CUEFRAME_CHECKS
    AllowSetForegroundWindow(p.pid);
#endif
    COPYDATASTRUCT data{asBubble ? InstanceGate::activateBubble : InstanceGate::activate, DWORD(ticket.size()),
                        ticket.empty() ? nullptr : (void*)ticket.data()};
    if (!board.empty())
        data = {InstanceGate::activateBoard, DWORD(board.native().size() * sizeof(wchar_t)), (void*)board.c_str()};
    DWORD_PTR accepted = 0;
    bool sent = SendMessageTimeoutW(p.window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data),
                                    SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 2500, &accepted) != 0;
    // The owner activates the requested tool. Focusing its floating strip
    // afterwards would steal focus from the board, editor or paste target.
    if (board.empty() && (!sent || !accepted))
        raiseWindow(p);
    return sent && accepted;
}
static bool retireWindow(const Peer& p, bool updating) {
    Handle process(OpenProcess(SYNCHRONIZE, FALSE, p.pid));
    if (!p.alive())
        return true;
    if (!process)
        return false;
    bool requested = false;
    // Older releases hide their primary window during capture. Never send a
    // close message to a capture surface, a worker, or a background MCP host.
    for (;;) {
        if (!p.alive())
            return true;
        if (p.modern) {
            DWORD_PTR response{};
            if (!SendMessageTimeoutW(p.window, InstanceGate::retire, updating ? GetCurrentProcessId() : 0, 0,
                                     SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 2000, &response))
                return !p.alive();
            if (response == 1)
                break;
            if (updating || response != 2)
                return false;
            if (!requested) {
                requested = true;
                if (p.build < firstStateIPC && !IsWindowVisible(p.window))
                    surfaceToolbar(p);
                else
                    wake(p, {}, false);
            }
        } else if (IsWindowVisible(p.window)) {
            if (!PostMessageW(p.window, WM_CLOSE, 0, 0))
                return !p.alive();
            break;
        }
        if (WaitForSingleObject(process.get(), 400) == WAIT_OBJECT_0)
            return true;
    }
    // A legacy unsaved preview presents its normal save/discard dialog.
    // Cancellation or a hung process must never cause forced data loss.
    return WaitForSingleObject(process.get(), 15000) == WAIT_OBJECT_0 || !p.alive();
}
static void busy(const string& ticket) {
    if (validToken(ticket)) {
        auto file = receipt(ticket);
        if (readJson(file).value("state", "") == "pending")
            writeFile(file, R"({"state":"busy"})");
    }
}
} // namespace
const wchar_t* InstanceGate::windowClass() {
    return className;
}
uint64_t InstanceGate::version() {
    constexpr uint64_t v[] = {CUEFRAME_PARTS};
    return v[0] << 48 | v[1] << 32 | v[2] << 16 | v[3];
}
bool InstanceGate::recoverLegacyTools() {
    auto list = peers();
    if (list.empty())
        return false;
    auto& owner = list.front();
    return owner.build < firstStateIPC && surfaceToolbar(owner);
}
json InstanceGate::windowStatus() {
    auto list = peers();
    return list.empty() ? json{{"state", "closed"}} : describe(list.front());
}
string InstanceGate::notify(Change change) {
    auto h = FindWindowW(className, nullptr);
    if (!h)
        return "closed";
    DWORD_PTR result{};
    if (SendMessageTimeoutW(h, refresh, WPARAM(change), 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 1600, &result)) {
        if (result == 1)
            return "updated";
        if (result == 2)
            return "nextCapture";
    }
    return "busy";
}
bool InstanceGate::dismissLegacy() {
    // Pre-gate launchers can still be started from an old shortcut. Look up
    // only those known classes, and never repeat an unsaved-work prompt.
#ifdef CUEFRAME_CHECKS
    constexpr const wchar_t* classes[] = {L"CueFrame.Test.Legacy"};
#else
    constexpr const wchar_t* classes[] = {L"CueFrame.Studio",         L"CueFrame.Panel",
                                          L"CueFrame.Launcher.0.2.0", L"CueFrame.Launcher.0.2.1",
                                          L"CueFrame.Launcher.0.2.2", L"CueFrame.Launcher.0.2.3"};
#endif
    static vector<Peer> asked;
    std::erase_if(asked, [](const Peer& p) { return !p.alive(); });
    bool foreground = false;
    for (auto cls : classes) {
        HWND h = FindWindowW(cls, nullptr);
        if (!h || !IsWindowVisible(h) ||
            std::any_of(asked.begin(), asked.end(), [&](auto& p) { return p.window == h; }))
            continue;
        auto p = identify(h);
        if (!p.build || p.modern || p.build >= version() || !p.alive())
            continue;
        bool active = GetForegroundWindow() == h;
        if (PostMessageW(h, WM_CLOSE, 0, 0)) {
            asked.push_back(p);
            foreground |= active;
        }
    }
    return foreground;
}
InstanceGate::~InstanceGate() {
    release();
}
void InstanceGate::release() {
    if (owner)
        ReleaseMutex(lock);
    if (lock)
        CloseHandle(lock);
    owner = false;
    lock = nullptr;
}
bool InstanceGate::enter(const string& ticket, uint64_t build, bool asBubble, bool updating, const fs::path& board) {
    lock = CreateMutexW(nullptr, FALSE, gateName);
    auto status = lock ? WaitForSingleObject(lock, 5000) : WAIT_FAILED;
    owner = status == WAIT_OBJECT_0 || status == WAIT_ABANDONED;
    if (!owner) {
        if (status != WAIT_TIMEOUT)
            throw std::runtime_error("无法协调 CueFrame 窗口");
        busy(ticket);
        return false;
    }
    auto list = peers();
    bool useExisting = !list.empty() && list.front().build >= build;
    // A downloaded replacement may only take over the exact waiting owner.
    // Do not wake, replace or wait on another session if the user moved on.
    if (updating && (list.size() != 1 || useExisting || !list.front().modern))
        return false;
    for (size_t i = useExisting ? 1 : 0; i < list.size(); ++i) {
        if (!retireWindow(list[i], updating)) {
            if (!updating)
                raiseWindow(list[i]);
            busy(ticket);
            return false;
        }
    }
    if (useExisting && list.front().alive()) {
        if (!wake(list.front(), ticket, asBubble, board)) {
            if (!list.front().alive())
                return true;
            busy(ticket);
        }
        return false;
    }
    return true;
}
void InstanceGate::ready(HWND window, uint64_t build) {
    if (!SetPropW(window, buildKey, reinterpret_cast<HANDLE>(build)))
        throw std::runtime_error("无法标记 CueFrame 窗口版本");
    release();
}
} // namespace cf

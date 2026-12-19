#include "studio.h"
#include "gate_tokens.h"
#include "version.h"
#include "storage.h"

namespace cf {
namespace {
constexpr DWORD frameStyle = WS_POPUP | WS_THICKFRAME | WS_SYSMENU;
constexpr auto toolClass = L"CueFrame.Tool";
bool passive(HWND h) {
    return (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_NOACTIVATE) != 0;
}
fs::path positionFile(const char* role) {
    return data() / (L"window-" + wide(role) + L".json");
}
} // namespace
bool Studio::ToolWindow::visible() const {
    DWORD cloaked = 0;
    return ready && hwnd && IsWindowVisible(hwnd) && !IsIconic(hwnd) &&
           MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) &&
           (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || !cloaked);
}
bool Studio::protectTool() const {
    return (canvas.wanted && !canvas.ready) || (library.wanted && !library.ready) || (prefs.wanted && !prefs.ready);
}
void Studio::rememberTool(ToolWindow& tool) {
    if (!tool.hwnd || tool.fullscreen || IsIconic(tool.hwnd) || passive(tool.hwnd))
        return;
    WINDOWPLACEMENT p{sizeof(p)};
    if (!GetWindowPlacement(tool.hwnd, &p))
        return;
    const auto& r = p.rcNormalPosition; // Tool windows use screen coordinates.
    try {
        writeFile(positionFile(tool.role),
                  json{{"x", r.left}, {"y", r.top}, {"w", width(r)}, {"h", height(r)}, {"maximized", tool.maximized}}
                      .dump());
    } catch (const std::exception&) {
    }
}

bool Studio::ensureTool(ToolWindow& tool) {
    if (closing || !environment)
        return false;
    tool.wanted = true;
    if (tool.hwnd)
        return tool.ready;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = toolDispatch;
    wc.lpszClassName = toolClass;
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(GetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND));
    RegisterClassExW(&wc);
    RECT r{};
    GetWindowRect(hwnd, &r);
    auto area = workArea(r);
    const auto dpi = GetDpiForWindow(hwnd);
    auto px = [dpi](int value) { return MulDiv(value, dpi, 96); };
    const bool board = &tool == &canvas, settings = &tool == &prefs;
    int w = board ? min(px(1440), int(width(area) * .91)) : px(settings ? 680 : 470);
    int h = board ? min(px(940), int(height(area) * .90)) : px(settings ? 492 : 520);
    int x = area.left + (width(area) - w) / 2, y = area.top + (height(area) - h) / 2;
    try {
        auto saved = readJson(positionFile(tool.role));
        if (saved.is_object()) {
            auto l = saved.at("x").get<int>(), t = saved.at("y").get<int>();
            auto sw = saved.at("w").get<int>(), sh = saved.at("h").get<int>();
            if (l >= -1000000 && l <= 1000000 && t >= -1000000 && t <= 1000000 && sw >= 320 && sw <= 65536 &&
                sh >= 260 && sh <= 65536) {
                auto old = rect(l, t, sw, sh);
                if (MonitorFromRect(&old, MONITOR_DEFAULTTONULL)) {
                    area = workArea(old);
                    w = sw;
                    h = sh;
                    x = l;
                    y = t;
                    tool.maximized = board && saved.value("maximized", false);
                }
            }
        }
    } catch (const std::exception&) {
    }
    w = min(w, width(area));
    h = min(h, height(area));
    x = clamp<LONG>(x, area.left, area.right - w);
    y = clamp<LONG>(y, area.top, area.bottom - h);
#ifdef CUEFRAME_CHECKS
    if (passive(hwnd)) {
        x = desktop().left - 2600;
        y = desktop().top - 1600;
        if (board) {
            w = 1280;
            h = 800;
        }
        tool.maximized = false;
    }
#endif
    auto title = board ? L"CueFrame · 参考画板" : settings ? L"CueFrame · 设置" : L"CueFrame · 本地素材";
    if (!CreateWindowExW(WS_EX_TOOLWINDOW | (passive(hwnd) ? WS_EX_NOACTIVATE : 0), toolClass, title,
                         frameStyle | (board ? WS_MAXIMIZEBOX : 0), x, y, w, h, nullptr, nullptr, wc.hInstance,
                         &tool)) {
        tool.wanted = false;
        throw std::runtime_error("无法打开工具窗口");
    }
    BOOL dark = TRUE;
    DwmSetWindowAttribute(tool.hwnd, 20, &dark, sizeof(dark));
    auto hr = environment->CreateCoreWebView2Controller(
        tool.hwnd, Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                       [this, &tool](HRESULT status, ICoreWebView2Controller* control) {
                           if (closing || !tool.hwnd)
                               return S_OK;
                           try {
                               check(status, "无法创建工具界面");
                               check(attach(control, &tool), "无法加载工具界面");
                           } catch (const std::exception& e) {
                               disposeTool(tool);
                               hint(e.what());
                           }
                           return S_OK;
                       })
                       .Get());
    if (FAILED(hr)) {
        disposeTool(tool);
        throw std::runtime_error("无法初始化工具窗口");
    }
    return false;
}
void Studio::disposeTool(ToolWindow& tool) {
    if (tool.hwnd && tool.ready && IsWindowVisible(tool.hwnd))
        rememberTool(tool);
    tool.ready = tool.wanted = false;
    if (tool.controller)
        tool.controller->Close();
    tool.controller.Reset();
    tool.web.Reset();
    if (tool.hwnd) {
        DestroyWindow(tool.hwnd);
        tool.hwnd = nullptr;
    }
}

void Studio::presentTool(ToolWindow& tool) {
    if (!tool.ready || closing)
        return;
    HWND h = tool.hwnd;
    tool.wanted = true;
    if (!passive(h) && !tool.fullscreen && !IsZoomed(h) && !IsIconic(h)) {
        RECT r{};
        GetWindowRect(h, &r);
        auto area = workArea(r);
        int w = min(width(r), width(area)), ht = min(height(r), height(area));
        if (r.left < area.left || r.top < area.top || r.right > area.right || r.bottom > area.bottom)
            SetWindowPos(h, nullptr, area.left + (width(area) - w) / 2, area.top + (height(area) - ht) / 2, w, ht,
                         SWP_NOACTIVATE | SWP_NOZORDER);
    }
    tool.controller->put_IsVisible(TRUE);
    ShowWindow(h, passive(h) ? SW_SHOWNOACTIVATE : tool.maximized ? SW_MAXIMIZE : IsIconic(h) ? SW_RESTORE : SW_SHOW);
    fitTool(tool);
    if (&tool == &canvas)
        boardTop();
    else if (desk.active && desk.top && IsWindowVisible(canvas.hwnd))
        // A pinned, maximized board must not cover a newly requested tool.
        // The active tool borrows the same z-order band until it loses focus.
        SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
    if (!passive(h))
        SetForegroundWindow(h);
    raiseBubble();
}
void Studio::concealTool(ToolWindow& tool) {
    tool.wanted = false;
    if (!tool.ready)
        return;
    if (tool.fullscreen)
        fitToolVideo(tool, false);
    rememberTool(tool);
    deliver(tool.web.Get(), {{"event", "hideTool"}});
    ShowWindow(tool.hwnd, SW_HIDE);
    if (&tool != &canvas && (GetWindowLongPtrW(tool.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST))
        SetWindowPos(tool.hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
    tool.controller->put_IsVisible(FALSE);
}
void Studio::closeTool(ToolWindow& tool) {
    if (&tool == &canvas) {
        if (!desk.capture)
            hideBoard();
        return;
    }
    if (&tool == &prefs) {
        if (testing)
            audition.finish();
        if (keyMode == KeyMode::editing)
            routeKeys(KeyMode::normal);
    } else {
        if (overlay && overlay->parked()) {
            receive({{"action", "selectionChoice"}, {"discard", false}});
            return;
        }
        // WebView2 may defer the DOM dialog close event while hidden.
        // Native approval ends as soon as its window closes.
        confirming = false;
        quitPending = false;
        if (!waitingAck && !isDraft(current))
            current.clear();
    }
    concealTool(tool);
    ensureFloating();
}
void Studio::openSettings(const json& intent) {
    prefs.intent = {
        {"event", "showTool"}, {"tab", intent.value("tab", "")}, {"message", intent.value("message", "")}};
    if (ensureTool(prefs) && !overlay) {
        presentTool(prefs);
        deliver(prefs.web.Get(), prefs.intent);
    }
}
void Studio::openLibrary(bool resume) {
    library.intent = {{"event", "showTool"}, {"resume", resume || waitingAck || isDraft(current)}};
    if (ensureTool(library) && (!overlay || overlay->parked())) {
        presentTool(library);
        deliver(library.web.Get(), library.intent);
    }
}
void Studio::openRequested() {
    if (desk.requested == L"@settings") {
        desk.requested.clear();
        openSettings();
    } else if (desk.requested == L"@history") {
        desk.requested.clear();
        openLibrary();
    } else if (!desk.requested.empty())
        showBoard();
}
void Studio::toolReady(ToolWindow& tool) {
    tool.ready = true;
    initialize(tool.web.Get(), tool.role);
    if (&tool == &prefs) {
        notifyUpdate();
        refreshKeys();
    }
    if (!tool.wanted || closing || (overlay && !overlay->parked()))
        return;
    if (&tool == &canvas) {
        showBoard(std::exchange(desk.intent, json::object()));
        return;
    }
    presentTool(tool);
    deliver(tool.web.Get(), tool.intent);
    if (&tool == &library) {
        if (!pendingPreview.is_null())
            deliver(tool.web.Get(), std::exchange(pendingPreview, json{}));
        if (overlay && overlay->parked())
            deliver(tool.web.Get(), {{"event", "selectionPending"}});
    }
}

void Studio::fitTool(ToolWindow& tool) {
    RECT r{};
    if (!tool.controller || !GetClientRect(tool.hwnd, &r) || IsRectEmpty(&r))
        return;
    if (!tool.fullscreen && &tool != &canvas) {
        int pad = MulDiv(gate::space, GetDpiForWindow(tool.hwnd), 96);
        InflateRect(&r, -pad, -pad);
    }
    tool.controller->put_Bounds(r);
}
void Studio::fitToolVideo(ToolWindow& tool, bool full) {
    if (full == tool.fullscreen || !tool.ready)
        return;
    auto h = tool.hwnd;
    RECT dest = tool.beforeFullscreen;
    if (full) {
        MONITORINFO monitor{sizeof(monitor)};
        if (!GetWindowRect(h, &tool.beforeFullscreen) ||
            !GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &monitor))
            return;
        dest = monitor.rcMonitor;
#ifdef CUEFRAME_CHECKS
        if (passive(h))
            dest = rect(desktop().left - 2600, desktop().top - 1600, 1280, 720);
#endif
    }
    tool.fullscreen = full;
    auto style = GetWindowLongPtrW(h, GWL_STYLE);
    SetWindowLongPtrW(h, GWL_STYLE, full ? style & ~WS_THICKFRAME : style | WS_THICKFRAME);
    SetWindowPos(h, nullptr, dest.left, dest.top, width(dest), height(dest),
                 SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER);
    fitTool(tool);
    deliver(tool.web.Get(), {{"event", "fullscreen"}, {"value", full}});
    raiseBubble();
}

LRESULT CALLBACK Studio::toolDispatch(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* t = static_cast<ToolWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        t->hwnd = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(t));
    }
    auto* t = reinterpret_cast<ToolWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!t)
        return DefWindowProcW(h, msg, wp, lp);
    try {
        return t->host->toolMessage(*t, msg, wp, lp);
    } catch (const std::exception& e) {
        t->host->hint(e.what());
        return 0;
    }
}
LRESULT Studio::toolMessage(ToolWindow& tool, UINT msg, WPARAM wp, LPARAM lp) {
    HWND h = tool.hwnd;
    switch (msg) {
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_CLOSE || (wp & 0xfff0) == SC_MINIMIZE) {
            closeTool(tool);
            return 0;
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE)
            raiseBubble();
        else if (&tool != &canvas && (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST))
            SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
        break;
    case WM_CLOSE:
        closeTool(tool);
        return 0;
    case WM_DPICHANGED: {
        RECT r = *reinterpret_cast<RECT*>(lp);
        SetWindowPos(h, nullptr, r.left, r.top, width(r), height(r), SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_NCCALCSIZE:
    case WM_NCPAINT:
        return 0;
    case WM_NCACTIVATE:
        return TRUE;
    case WM_NCHITTEST: {
        if (tool.fullscreen || IsZoomed(h))
            return HTCLIENT;
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(h, &p);
        RECT rc{};
        GetClientRect(h, &rc);
        int edge = MulDiv(5, GetDpiForWindow(h), 96);
        bool l = p.x < edge, r = p.x >= rc.right - edge, t = p.y < edge, b = p.y >= rc.bottom - edge;
        if (t)
            return l ? HTTOPLEFT : r ? HTTOPRIGHT : HTTOP;
        if (b)
            return l ? HTBOTTOMLEFT : r ? HTBOTTOMRIGHT : HTBOTTOM;
        return l ? HTLEFT : r ? HTRIGHT : HTCLIENT;
    }
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {
            PostMessageW(h, WM_CLOSE, 0, 0);
            return 0;
        }
        if (&tool == &canvas && tool.ready && !tool.fullscreen) {
            tool.maximized = IsZoomed(h) != FALSE;
            sendBoard({{"event", "board"}, {"what", "maximize"}, {"value", tool.maximized}});
            raiseBubble();
        }
        fitTool(tool);
        return 0;
    case WM_MOVE:
        if (tool.controller)
            tool.controller->NotifyParentWindowPositionChanged();
        break;
    case WM_EXITSIZEMOVE:
        rememberTool(tool);
        break;
    case WM_GETMINMAXINFO:
        if (!tool.fullscreen) {
            auto m = reinterpret_cast<MINMAXINFO*>(lp);
            int dpi = GetDpiForWindow(h);
            m->ptMinTrackSize = {MulDiv(&tool == &canvas ? 620 : 360, dpi, 96), MulDiv(420, dpi, 96)};
            MONITORINFO mon{sizeof(mon)};
            if (GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mon)) {
                m->ptMaxPosition = {mon.rcWork.left - mon.rcMonitor.left, mon.rcWork.top - mon.rcMonitor.top};
                m->ptMaxSize = {width(mon.rcWork), height(mon.rcWork)};
            }
        }
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
} // namespace cf

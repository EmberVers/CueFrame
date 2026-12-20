#include "studio.h"
#include "gate_tokens.h"

namespace cf {
// Gate paints a single antialiased border. DirectComposition presents its alpha
// directly, without a second rounded Win32 region or a rectangular backplate.
HRESULT Studio::attachBubble(ICoreWebView2CompositionController* control) {
    composition = control;
    check(DCompositionCreateDevice(nullptr, IID_PPV_ARGS(&compositor)), "无法创建气泡合成设备");
    check(compositor->CreateTargetForHwnd(hwnd, TRUE, &target), "无法创建气泡合成目标");
    check(compositor->CreateVisual(&visual), "无法创建气泡图层");
    check(target->SetRoot(visual.Get()), "无法设置气泡图层");
    check(composition->put_RootVisualTarget(visual.Get()), "无法连接气泡画面");
    check(compositor->Commit(), "无法显示气泡");
    ComPtr<ICoreWebView2Controller> instance;
    check(composition.As(&instance), "无法创建气泡控制器");
    return attach(instance.Get());
}

bool Studio::bubbleInput(UINT msg, WPARAM wp, LPARAM lp) {
    if (!composition)
        return false;
    POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    switch (msg) {
    case WM_MOUSEMOVE:
        if (!tracking) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd};
            tracking = TrackMouseEvent(&track) != FALSE;
        }
        break;
    case WM_MOUSELEAVE:
        tracking = false;
        if (GetTickCount64() >= feedbackUntil)
            bubbleTip.hide();
        break;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        SetCapture(hwnd);
        break;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        if (GetCapture() == hwnd)
            ReleaseCapture();
        break;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            HCURSOR cursor{};
            composition->get_Cursor(&cursor);
            SetCursor(cursor ? cursor : LoadCursor(nullptr, IDC_ARROW));
            return true;
        }
        return false;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        ScreenToClient(hwnd, &at);
        break;
    default:
        return false;
    }
    // WebView2 uses Win32 mouse message values and MK_* key flags.
    composition->SendMouseInput(static_cast<COREWEBVIEW2_MOUSE_EVENT_KIND>(msg),
                                static_cast<COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS>(LOWORD(wp)),
                                (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) ? GET_WHEEL_DELTA_WPARAM(wp) : 0, at);
    return true;
}

RECT Studio::bubbleRect() const {
    const auto dpi = GetDpiForWindow(hwnd);
    auto outward = [dpi](double v) { return int(std::ceil(v * dpi / 96.0)); };
    const int w = outward(max(gate::bubbleWidth, update.width));
    const int h = outward(gate::bubbleHeight);
#ifdef CUEFRAME_CHECKS
    if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE)
        return rect(desktop().left - 2400, desktop().top - 2400, w, h);
#endif
    const auto wa = workArea(bubbleAnchor ? rect(bubbleAnchor->x, bubbleAnchor->y, 1, 1) : launchArea);
    const int inset = outward(gate::inset);
    POINT at = bubbleAnchor.value_or(POINT{wa.right - w - inset, wa.bottom - h - inset});
    return rect(clamp(at.x, wa.left, max(wa.left, wa.right - w)), clamp(at.y, wa.top, max(wa.top, wa.bottom - h)), w,
                h);
}
void Studio::fitFrame() {
    RECT r{};
    if (controller && GetClientRect(hwnd, &r) && !IsRectEmpty(&r))
        controller->put_Bounds(r);
}
void Studio::placeBubble() {
    if (closing || !webReady || (overlay && !overlay->parked()))
        return;
    bubbleTip.hide();
    if (IsIconic(hwnd))
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    const auto dest = bubbleRect();
    SetWindowPos(hwnd, HWND_TOPMOST, dest.left, dest.top, width(dest), height(dest),
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    fitFrame();
    if (controller)
        controller->put_IsVisible(TRUE);
}
void Studio::raiseBubble() {
    if (!closing && webReady && !overlay && IsWindowVisible(hwnd))
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOMOVE | SWP_NOSIZE);
}
void Studio::ensureFloating() {
    if (closing || !webReady || overlay)
        return;
    if (IsIconic(hwnd) || !IsWindowVisible(hwnd))
        placeBubble();
    else if (!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST))
        raiseBubble();
}
void Studio::hint(const string& text) {
    RECT strip{};
    if (closing || !IsWindowVisible(hwnd) || !GetWindowRect(hwnd, &strip))
        return;
    bubbleTip.attach(hwnd);
    bubbleTip.show(wide(text), strip, strip.left + width(strip) / 2);
    SetTimer(hwnd, updateHintTimer, 3500, nullptr);
}
void Studio::rememberBubble() {
    if (overlay || IsIconic(hwnd))
        return;
    RECT box{};
    if (!GetWindowRect(hwnd, &box))
        return;
    bubbleAnchor = POINT{box.left, box.top};
    placeBubble();
    GetWindowRect(hwnd, &box);
    bubbleAnchor = POINT{box.left, box.top};
    try {
        writeFile(data() / L"bubble.json", json{{"x", box.left}, {"y", box.top}}.dump());
    } catch (const std::exception&) {
        // Keep the position in memory if this profile is read-only.
    }
}
void Studio::loadBubble() {
    const auto saved = readJson(data() / L"bubble.json");
    if (saved.contains("x") && saved.contains("y") && saved.at("x").is_number_integer() &&
        saved.at("y").is_number_integer()) {
        auto x = saved.at("x").get<int64_t>(), y = saved.at("y").get<int64_t>();
        if (x >= -1000000 && x <= 1000000 && y >= -1000000 && y <= 1000000)
            bubbleAnchor = POINT{LONG(x), LONG(y)};
    }
}
} // namespace cf

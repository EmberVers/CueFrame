#include "studio.h"
#include "instance.h"
#include "storage.h"
namespace cf {
namespace {
NOTIFYICONDATAW iconData(HWND window) {
    NOTIFYICONDATAW info{sizeof(info)};
    info.hWnd = window;
    info.uID = InstanceGate::trayId;
    return info;
}
} // namespace
void Studio::installTray() {
    if (closing)
        return;
    if (!taskbarCreated)
        taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    auto n = iconData(hwnd);
    n.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    n.uCallbackMessage = trayMessage;
    n.hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    if (!n.hIcon)
        n.hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
    wcscpy_s(n.szTip, L"CueFrame");
    // Keep a single (HWND, ID) across repeated broadcasts and dpi changes.
    // Explorer may still be starting when a launcher is restored.
    trayActive = n.hIcon && (Shell_NotifyIconW(NIM_MODIFY, &n) || Shell_NotifyIconW(NIM_ADD, &n));
    if (!trayActive) {
        SetTimer(hwnd, trayTimer, 2000, nullptr);
        return;
    }
    KillTimer(hwnd, trayTimer);
    n.uVersion = NOTIFYICON_VERSION_4;
    trayV4 = Shell_NotifyIconW(NIM_SETVERSION, &n) != FALSE;
}
void Studio::removeTray() {
    KillTimer(hwnd, trayTimer);
    if (trayActive) {
        auto n = iconData(hwnd);
        Shell_NotifyIconW(NIM_DELETE, &n);
    }
    trayActive = trayV4 = false;
    taskbarCreated = 0;
}
void Studio::hideToTray() {
    if (overlay || closing || !webReady || tucked)
        return;
    if (!trayActive)
        installTray();
    if (!trayActive) {
        error("通知区域暂不可用，请稍后再试");
        return;
    }
    if (fullscreen)
        fitVideo(false);
    if (testing)
        audition.finish();
    send({{"event", "tucked"}});
    tucked = true;
    ShowWindow(hwnd, SW_HIDE);
    if (controller)
        controller->put_IsVisible(FALSE);
}
void Studio::trayAction(WPARAM wp, LPARAM lp) {
    if (!trayActive || closing)
        return;
    const UINT id = trayV4 ? HIWORD(lp) : UINT(wp);
    const UINT event = LOWORD(lp);
    if (id != InstanceGate::trayId)
        return;
    if (event == NIN_SELECT || event == NIN_KEYSELECT || (!trayV4 && event == WM_LBUTTONUP)) {
        activate("", compact);
        return;
    }
    if (event != UINT(trayV4 ? WM_CONTEXTMENU : WM_RBUTTONUP))
        return;
    // A system popup during a recording would appear in the output.
    if (overlay) {
        activate("", compact);
        return;
    }
    enum : UINT { showWindow = 1, showBubble, hide, quit };
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    if (compact || tucked)
        AppendMenuW(menu, MF_STRING, showWindow, L"打开 CueFrame");
    if ((!compact || tucked) && canSwitch())
        AppendMenuW(menu, MF_STRING, showBubble, L"显示气泡");
    if (!tucked)
        AppendMenuW(menu, MF_STRING, hide, L"收起到托盘");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | ((confirming || waitingAck) ? MF_GRAYED : 0), quit, L"退出 CueFrame");
    POINT at{};
    GetCursorPos(&at);
    SetForegroundWindow(hwnd);
    auto choice =
        TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_RIGHTALIGN,
                         at.x, at.y, hwnd, nullptr);
    DestroyMenu(menu);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    if (closing || overlay || !IsWindow(hwnd))
        return;
    switch (choice) {
    case showWindow:
        activate("");
        break;
    case showBubble:
        activate("", true);
        break;
    case hide:
        hideToTray();
        break;
    case quit:
        if (tucked && isDraft(current))
            revealLauncher(false);
        checkClose();
        break;
    default: {
        auto n = iconData(hwnd);
        Shell_NotifyIconW(NIM_SETFOCUS, &n);
        break;
    }
    }
}
} // namespace cf

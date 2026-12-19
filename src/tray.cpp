#include "studio.h"
#include "instance.h"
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
HMENU Studio::trayMenu() const {
    HMENU menu = CreatePopupMenu();
    if (menu) {
        AppendMenuW(menu, MF_STRING, UINT(TrayChoice::focus), L"找回气泡");
        AppendMenuW(menu, MF_STRING | ((observer ? observer->saving() : !canStartObserver()) ? MF_GRAYED : 0),
                    UINT(TrayChoice::observe), observer ? L"结束旁拍" : L"拍摄 CueFrame");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (canQuitFromTray() ? 0 : MF_GRAYED), UINT(TrayChoice::quit), L"退出 CueFrame");
    }
    return menu;
}
void Studio::trayChoice(TrayChoice choice) {
    if (closing || overlay || !IsWindow(hwnd))
        return;
    switch (choice) {
    case TrayChoice::focus:
        activate("", true);
        break;
    case TrayChoice::history:
        openLibrary();
        break;
    case TrayChoice::settings:
        openSettings();
        break;
    case TrayChoice::board:
        showBoard();
        break;
    case TrayChoice::observe:
        if (observer)
            observer->requestClose();
        else
            startObserver();
        break;
    case TrayChoice::quit:
        quitFromTray();
        break;
    default: {
        auto n = iconData(hwnd);
        Shell_NotifyIconW(NIM_SETFOCUS, &n);
        break;
    }
    }
}
void Studio::bubbleMenu() {
    if (closing || overlay || !IsWindowVisible(hwnd))
        return;
    bubbleTip.hide();
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    AppendMenuW(menu, MF_STRING, UINT(TrayChoice::history), L"本地素材");
    AppendMenuW(menu, MF_STRING, UINT(TrayChoice::board), L"参考画板");
    AppendMenuW(menu, MF_STRING, UINT(TrayChoice::settings), L"设置");
    POINT at{};
    GetCursorPos(&at);
    SetForegroundWindow(hwnd);
    auto choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, hwnd, nullptr);
    DestroyMenu(menu);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    if (choice)
        trayChoice(static_cast<TrayChoice>(choice));
}
void Studio::trayAction(WPARAM wp, LPARAM lp) {
    if (!trayActive || closing)
        return;
    const UINT id = trayV4 ? HIWORD(lp) : UINT(wp);
    const UINT event = LOWORD(lp);
    if (id != InstanceGate::trayId)
        return;
    if (event == NIN_SELECT || event == NIN_KEYSELECT || (!trayV4 && event == WM_LBUTTONUP)) {
        activate("");
        return;
    }
    if (event != UINT(trayV4 ? WM_CONTEXTMENU : WM_RBUTTONUP))
        return;
    // A system popup during a recording would appear in the output.
    if (overlay) {
        if (observer)
            observer->showObserver(true, overlay.get());
        else
            activate("");
        return;
    }
    HMENU menu = trayMenu();
    if (!menu)
        return;
    POINT at{};
    GetCursorPos(&at);
    SetForegroundWindow(hwnd);
    auto choice =
        TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_RIGHTALIGN,
                         at.x, at.y, hwnd, nullptr);
    DestroyMenu(menu);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    trayChoice(static_cast<TrayChoice>(choice));
}
} // namespace cf

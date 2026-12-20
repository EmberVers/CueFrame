#pragma once
#include "common.h"
namespace cf {
// The lock covers discovery through CreateWindow, not the WebView message loop.
// Subsequent launches can therefore wake the existing UI or request an upgrade.
class InstanceGate {
    HANDLE lock = nullptr;
    bool owner = false;

  public:
    InstanceGate() = default;
    InstanceGate(const InstanceGate&) = delete;
    InstanceGate& operator=(const InstanceGate&) = delete;
    ~InstanceGate();
    static const wchar_t* windowClass();
    static uint64_t version();
    static constexpr ULONG_PTR activate = 0x43465531; // CFU1
    static constexpr ULONG_PTR activateBubble = 0x43465532;
    static constexpr ULONG_PTR activateBoard = 0x43465533;
    static constexpr UINT inspect = WM_APP + 35;
    // inspect(2) reports independent, visible tools. Old hosts ignore wp=2 and
    // return their ordinary State, so a tool mask must have its own marker.
    static constexpr LRESULT toolState = 0x100, settingsVisible = 1, historyVisible = 2, boardVisible = 4;
    // Report registration separately from the saved chord. No clipboard data crosses IPC.
    static constexpr LRESULT linkState = 0x200, linkBound = 0x400, linkBusy = 0x800;
    static constexpr UINT trayId = 101;
    enum State : LRESULT {
        unknown,
        launching,
        window,
        bubble,
        selecting,
        selectionReady,
        reviewing,
        recording,
        paused,
        saving,
        protectedView,
        tray,
        boardView
    };
    static constexpr UINT retire = WM_APP + 33;
    static constexpr UINT refresh = WM_APP + 34;
    enum Change { keysChanged = 1, preferencesChanged, historyChanged, checkHistory };
    static json windowStatus();
    static bool recoverLegacyTools();
    static string notify(Change change);
    static bool dismissLegacy();
    bool enter(const string& ticket, uint64_t build = version(), bool asBubble = false, bool updating = false,
               const fs::path& board = {});
    void ready(HWND window, uint64_t build = version());
    void release();
};
} // namespace cf

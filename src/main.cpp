#include "common.h"
#include "controls.h"
#include "plugin.h"
#include "studio.h"
#include "board_store.h"
#include "update.h"
#include <commctrl.h>
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int argc = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &argc);
    auto arg = [&](int i) -> std::wstring { return args && i < argc ? args[i] : L""; };
    auto mode = arg(1);
    if (auto result = cf::updates::forward(mode)) {
        LocalFree(args);
        return *result;
    }
    if (mode == L"--cli") {
        // Explorer starts Install.cmd in a console. Preserve pipes used by agents.
        if (auto out = GetStdHandle(STD_OUTPUT_HANDLE); !out || out == INVALID_HANDLE_VALUE)
            AttachConsole(ATTACH_PARENT_PROCESS);
        cf::vector<cf::string> parts;
        for (int i = 2; i < argc; ++i)
            parts.push_back(cf::utf8(arg(i)));
        LocalFree(args);
        return cf::cli(parts);
    }
    auto ticket = cf::utf8(arg(2));
    cf::fs::path target;
    if (mode == L"--settings" || mode == L"--history")
        target = mode == L"--settings" ? L"@settings" : L"@history";
    else if (mode == L"--board")
        target = arg(2).empty() ? cf::fs::path(L"@board") : cf::fs::path(arg(2));
    else if (auto ext = cf::board::extension(mode); ext == ".frameref" || ext == ".pur")
        target = mode;
    LocalFree(args);
    if (mode == L"--mcp")
        return cf::serve();
    try {
        INITCOMMONCONTROLSEX ic{sizeof(ic), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
        InitCommonControlsEx(&ic);
        cf::Runtime runtime;
        cf::Studio window;
        return window.run(mode == L"--panel" && cf::validToken(ticket) ? ticket : "",
                          mode == L"--bubble" || mode == L"--upgrade-bubble",
                          mode == L"--upgrade" || mode == L"--upgrade-bubble", target);
    } catch (const std::exception& e) {
        MessageBoxW(nullptr, cf::wide(e.what()).c_str(), L"CueFrame", MB_ICONERROR);
        return 1;
    }
}

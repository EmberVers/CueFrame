#pragma once
#include "studio.h"
#include "gate_tokens.h"
#include "instance.h"
#include "fixtures.h"
#include "timeline.h"
#include <commctrl.h>
namespace cf {
// Ask Windows to repaint at the instant a new rectangle becomes observable,
// before the mouse handler returns. Reading only the final crop misses this race.
struct DragProbe {
    RECT area{};
    int frames = 0, stale = 0, moves = 0;
    static DWORD pixel(int x, int y) {
        return RGB(x & 255, y & 255, (x % 17 == 0 || y % 19 == 0) ? 255 : 42);
    }
    void sample(HWND wnd, bool force = true) {
        if (force)
            RedrawWindow(wnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
        auto dc = GetDC(wnd);
        bool bad = false;
        for (int y = area.top + 24; y < area.bottom - 22; y += 31)
            for (int x = area.left + 24; x < area.right - 22; x += 37) {
                POINT p{x, y};
                ScreenToClient(wnd, &p);
                bad |= GetPixel(dc, p.x, p.y) != pixel(x, y);
            }
        ReleaseDC(wnd, dc);
        ++frames;
        stale += bad;
    }
    static LRESULT CALLBACK watch(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
        auto result = DefSubclassProc(w, msg, wp, lp);
        if (msg == WM_WINDOWPOSCHANGED) {
            auto& probe = *reinterpret_cast<DragProbe*>(ref);
            ++probe.moves;
            probe.sample(w);
        }
        return result;
    }
};
// No user desktop. This test creates an isolated Win32 desktop before any COM
// or UI objects. No mouse/keyboard injection and no real audio endpoints.
struct Harness {
    static void checkRecordingAudio(const fs::path& dir, json& doc) {
        struct Silence final : Sound {
            void read(Tick, std::span<float> out) override { std::fill(out.begin(), out.end(), 0.f); }
        };
        // Run the actual capture, mix and finalization code on a fixed test image.
        auto open = [](const string& id, bool system) -> std::unique_ptr<Sound> {
            if (id == "missing")
                throw std::runtime_error("fixture device unavailable");
            if (system)
                return std::make_unique<QuietSine>();
            return std::make_unique<Silence>();
        };
        auto source = std::make_shared<Scene>();
        auto& scene = *source;
        scene.area = rect(0, 0, 320, 180);
        scene.still = std::make_shared<Surface>(320, 180);
        std::fill_n(scene.still->pixels, 320 * 180, 0xff192854);
        for (const string kind : {"quiet", "mixed", "system", "missing"}) {
            Settings cfg;
            cfg.device = kind;
            cfg.cursor = false;
            cfg.fps = 15;
            cfg.mic = kind != "system";
            cfg.system = kind == "mixed" || kind == "system";
            Recorder take;
            auto file = dir / (wide(token()) + L".mp4");
            take.start(source, cfg, file, open);
            const auto target = kind == "quiet" ? second * 9 / 2 : second / 2;
            auto timeout = now() + second * 10;
            while (!take.meter.finished && take.meter.elapsed < target && now() < timeout)
                Sleep(5);
            take.stop();
            take.join();
            auto& r = take.report;
            doc["sound"][kind] = r.describe();
            if (kind == "missing") {
                require(r.error == "fixture device unavailable" && r.file.empty() && !fs::exists(file),
                        "real device errors must still reach the user");
                require(!fs::exists(file.replace_extension(L".part.mp4")), "failed start leaked a temporary movie");
                continue;
            }
            require(r.error.empty() && r.file == file && r.duration >= target && !r.heard,
                    "silent microphone produced a recording error");
            require((r.peak > .001f) == cfg.system, "loopback did not remain independent of mic silence");
            require(take.meter.silent == (kind == "quiet"), "silent meter timeout changed");
        }
    }
    static void smoke(const fs::path& dir, json& doc) {
        bool called = false;
        Result r;
        HWND sample = CreateWindowExW(0, L"STATIC", L"CueFrame test", WS_POPUP | WS_VISIBLE, 100, 100, 900, 560,
                                      nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!sample)
            throw std::runtime_error("Cannot create fixture window");
        HDC screen = GetDC(sample);
        RECT demo{0, 0, 900, 560};
        auto sampleBrush = CreateSolidBrush(RGB(25, 40, 84));
        FillRect(screen, &demo, sampleBrush);
        DeleteObject(sampleBrush);
        ReleaseDC(sample, screen);
        Settings c;
        c.mic = c.system = false;
        c.fps = 15;
        c.follow = true;
        c.maxEdge = 1280;
        // Use the real Studio window procedure on this isolated test desktop.
        Studio owner;
        owner.webReady = true;
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = Studio::dispatch;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"CueFrame.Test.Restore";
        RegisterClassExW(&wc);
        auto host = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Wake fixture", WS_POPUP, -27000, -27000,
                                    424, 462, nullptr, nullptr, wc.hInstance, &owner);
        require(host != nullptr, "cannot create the test launcher");
        auto open = [&](bool bubble = false) {
            COPYDATASTRUCT data{bubble ? InstanceGate::activateBubble : InstanceGate::activate, 0, nullptr};
            return SendMessageW(host, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data)) == TRUE;
        };
        auto state = [&]() { return SendMessageW(host, InstanceGate::inspect, 0, 0); };
        require(open() && IsWindowVisible(host) && MonitorFromWindow(host, MONITOR_DEFAULTTONULL),
                "offscreen launcher not recovered");
        require(open(true) && state() == InstanceGate::bubble, "could not open bubble");
        require(open() && state() == InstanceGate::bubble, "legacy open did not focus bubble");
        auto visibleBubble = [&] {
            auto style = GetWindowLongPtrW(host, GWL_EXSTYLE);
            return state() == (owner.observer && owner.observer->selecting() ? InstanceGate::protectedView : InstanceGate::bubble) &&
                   !owner.closing && IsWindowVisible(host) &&
                   !IsIconic(host) && (style & WS_EX_TOOLWINDOW) && (style & WS_EX_TOPMOST) &&
                   !(style & WS_EX_APPWINDOW);
        };
        SendMessageW(host, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        require(visibleBubble(), "system minimize lost the bubble");
        SendMessageW(host, WM_CLOSE, 0, 0);
        SendMessageW(host, WM_SYSCOMMAND, SC_CLOSE, 0);
        require(visibleBubble(), "repeated close exited the bubble");
        RECT original{};
        GetWindowRect(host, &original);
        auto wa = workArea(original);
        auto checkHint = [&](double anchor) {
            SetActiveWindow(sample);
            owner.receive({{"action", "bubbleTip"}, {"label", "录屏讲解"}, {"anchor", anchor}});
            HWND tip = owner.bubbleTip.handle();
            RECT t{}, b{}, intersect{};
            GetWindowRect(host, &b);
            require(tip && IsWindowVisible(tip) && GetWindowRect(tip, &t) && width(t) > 0 && height(t) > 0,
                    "bubble hint not visible");
            require(!IntersectRect(&intersect, &b, &t) && t.left >= wa.left && t.right <= wa.right &&
                        t.top >= wa.top && t.bottom <= wa.bottom,
                    "bubble hint clipped or obscured a command");
            require(GetActiveWindow() == sample && (GetWindowLongPtrW(tip, GWL_EXSTYLE) & WS_EX_NOACTIVATE),
                    "bubble hint took focus");
            auto& surface = owner.bubbleTip.image;
            const auto pixels = surface.pixels;
            const int count = surface.w * surface.h;
            require(surface.w == width(t) && surface.h == height(t) &&
                        std::count(pixels, pixels + count, gate::tipBg) > count / 2 &&
                        std::count_if(
                            pixels, pixels + count,
                            [](uint32_t color) {
                                if ((color >> 24) != 255) return false;
                                for (int shift : {0,8,16})
                                    if (std::abs(int((color >> shift) & 255) - int((gate::tipInk >> shift) & 255))>60)
                                        return false;
                                return true;
                            }) > 8,
                    "bubble hint missing Gate background or text");
            doc["hintGeometry"].push_back(
                {{"tip", {t.left, t.top, t.right, t.bottom}}, {"bar", {b.left, b.top, b.right, b.bottom}}});
            if (anchor > .5)
                surface.png(dir / L"bubble-tooltip.png");
            owner.receive({{"action", "bubbleTip"}});
            require(!IsWindowVisible(tip), "native tooltip stayed visible");
        };
        checkHint(.93);
        SetWindowPos(host, nullptr, wa.left, wa.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
        checkHint(.04);
        doc["bubbleHints"] = "top left and bottom right, outside strip, no focus, Gate colors";
        SetWindowPos(host, nullptr, wa.left + 41, wa.top + 63, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
        SendMessageW(host, WM_EXITSIZEMOVE, 0, 0);
        RECT moved{}, returned{};
        GetWindowRect(host, &moved);
        require(moved.left == wa.left + 41 && moved.top == wa.top + 63, "bubble drag snapped back");
        Studio restored;
        restored.loadBubble();
        require(restored.bubbleAnchor && restored.bubbleAnchor->x == moved.left &&
                    restored.bubbleAnchor->y == moved.top,
                "bubble position lost during restart");
        require(open() && visibleBubble(), "legacy open lost the floating strip");
        SendMessageW(host, WM_CLOSE, 0, 0);
        GetWindowRect(host, &returned);
        require(visibleBubble() && EqualRect(&moved, &returned), "close moved the bubble");
        owner.bubbleAnchor = POINT{-700000, 900000};
        SendMessageW(host, WM_DISPLAYCHANGE, 0, 0);
        GetWindowRect(host, &returned);
        auto area = workArea(returned);
        require(visibleBubble() && area.left <= returned.left && area.top <= returned.top &&
                    area.right >= returned.right && area.bottom >= returned.bottom,
                "lost bubble after display change");
        owner.bubbleAnchor = restored.bubbleAnchor;
        require(open() && visibleBubble(), "could not reopen");
        ShowWindow(host, SW_MINIMIZE);
        MSG restore{};
        while (PeekMessageW(&restore, host, WM_APP, 0xbfff, PM_REMOVE))
            DispatchMessageW(&restore);
        GetWindowRect(host, &returned);
        require(visibleBubble() && EqualRect(&moved, &returned), "direct Windows minimize left no bubble");
        require(open() && !IsIconic(host), "minimized launcher not restored");
        doc["bubble"] = "close, Alt+F4, system and direct minimize, topmost, position, monitor recovery";
        ShowWindow(host, SW_HIDE);
        owner.overlay = owner.makeOverlay();
        owner.overlay->sheet.resize(width(desktop()), height(desktop()));
        owner.overlay->begin(true, c, [&](Result result) { owner.result = std::move(result); });
        require(state() == InstanceGate::selecting && open(true) && owner.result.has_value(),
                "unconfirmed picker stuck");
        owner.endCapture();
        require(IsWindowVisible(host) && state() == InstanceGate::bubble,
                "return from picker did not restore bubble");
        require(open(), "could not reopen from the bubble");
        ShowWindow(host, SW_HIDE);
        auto click = [](Overlay& picker, Overlay::Cmd cmd, int sample = -1, bool covered = false) {
            auto it = std::find_if(picker.toolbar.items.begin(), picker.toolbar.items.end(),
                                   [&](auto& v) { return v.id == cmd && (sample < 0 || v.sample == sample); });
            require(it != picker.toolbar.items.end(), "missing toolbar action");
            auto bounds = it->box;
            POINT p{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
            int id = picker.hit(p);
            if (covered)
                require(id < 0, "an obscured button was still clickable");
            else
                require(id >= 0 && picker.toolbar.items[id].id == cmd && (sample < 0 || picker.toolbar.items[id].sample == sample),
                        "toolbar hit mismatch");
            HWND wnd = picker.bar;
            if (id >= int(picker.toolbar.mainCount)) {
                wnd = picker.properties;
                require(IsWindowVisible(wnd), "property was not shown");
                MapWindowPoints(picker.bar, wnd, &p, 1);
            }
            SendMessageW(wnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x, p.y));
            SendMessageW(wnd, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
        };
        auto checkBarSwitch = [](Overlay& picker, bool enabled = false) {
            using Cmd = Overlay::Cmd;
            auto isSwitch = [](const auto& item) { return item.id == Cmd::includeBar; };
            const auto count = std::count_if(picker.toolbar.items.begin(), picker.toolbar.items.end(), isSwitch);
            if (picker.subject || (picker.ready() && !picker.wantVideo)) {
                require(count == 0, "toolbar capture offered on a screenshot or observer");
                return;
            }
            require(count == 1, "missing or duplicate toolbar capture switch");
            auto item = std::find_if(picker.toolbar.items.begin(), picker.toolbar.items.end(), isSwitch);
            require(item + 1 != picker.toolbar.items.end() && (item + 1)->id == Cmd::freeze && item->text.empty() &&
                        picker.tooltip(*item) == (enabled ? L"不录入工具栏" : L"录入工具栏"),
                    "toolbar capture icon or tooltip incorrect");
            GdiFlush();
            int warm = 0;
            const auto box = item->box;
            for (int y = box.top; y < box.bottom; ++y)
                for (int x = box.left; x < box.right; ++x) {
                    auto pixel = picker.toolbar.strip.pixels[y * picker.toolbar.strip.w + x];
                    int red = (pixel >> 16) & 255, green = (pixel >> 8) & 255, blue = pixel & 255;
                    warm += red > 150 && red - green > 45 && green - blue > 20;
                }
            require((warm >= 3) == enabled, "toolbar switch color disagrees with its action");
        };
        auto colors = [&](Overlay& picker, const wchar_t* filename) {
            using Cmd = Overlay::Cmd;
            const auto active = picker.scene.ink.active;
            const auto color = picker.toolbar.swatch;
            const auto area = picker.choice, bar = picker.toolbar.barRect;
            auto primary = [&]() {
                auto cmd = !picker.ready() ? Cmd::stop : picker.wantVideo ? Cmd::record : Cmd::png;
                auto button =
                    std::find_if(picker.toolbar.items.begin(), picker.toolbar.items.end(), [&](auto& v) { return v.id == cmd; });
                require(button != picker.toolbar.items.end(), "palette lost the primary action");
                return button->box;
            };
            const auto before = primary();
            click(picker, Cmd::color);
            auto after = primary();
            require(picker.toolbar.panel == Cmd::color && EqualRect(&bar, &picker.toolbar.barRect) && EqualRect(&before, &after) &&
                        EqualRect(&area, &picker.choice),
                    "palette moved toolbar, primary button or selection");
            require(std::count_if(picker.toolbar.items.begin(), picker.toolbar.items.end(),
                                  [](const auto& v) { return v.id == Cmd::chooseColor; }) == 7,
                    "palette incomplete");
            RECT popup{}, overlap{};
            require(GetWindowRect(picker.properties, &popup) && !IntersectRect(&overlap, &bar, &popup) &&
                        IsWindowVisible(picker.properties) && EqualRect(&picker.toolbar.popupRect, &popup),
                    "palette overlapped the toolbar");
            picker.toolbar.popup.png(dir / filename);
            SendMessageW(picker.rootWnd, WM_KEYDOWN, VK_ESCAPE, 1);
            SendMessageW(picker.rootWnd, WM_KEYDOWN, VK_ESCAPE, (1LL << 30) | 1);
            SendMessageW(picker.rootWnd, WM_KEYUP, VK_ESCAPE, 1);
            require(!picker.toolbar.panel && picker.running() && !picker.closing && picker.toolbar.swatch == color,
                    "Esc closed the selection or changed the ink");
            click(picker, Cmd::color);
            SendMessageW(picker.bar, WM_RBUTTONUP, 0, MAKELPARAM(24, 12));
            require(!picker.toolbar.panel && picker.scene.ink.active == active && EqualRect(&area, &picker.choice),
                    "right-click on the palette changed the current tool or selection");
            click(picker, Cmd::color);
            click(picker, Cmd::chooseColor, 3);
            require(!picker.toolbar.panel && picker.toolbar.swatch == 3 && picker.scene.ink.active == active,
                    "ink choice lost");
        };
        auto select = [](Overlay& picker, POINT from, POINT to) {
            require(picker.selecting(), "picker was not waiting for a selection");
            auto point = [&](POINT p) {
                require(ScreenToClient(picker.rootWnd, &p), "bad picker coordinates");
                return MAKELPARAM(p.x, p.y);
            };
            SendMessageW(picker.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, point(from));
            SendMessageW(picker.rootWnd, WM_MOUSEMOVE, MK_LBUTTON, point(to));
            SendMessageW(picker.rootWnd, WM_LBUTTONUP, 0, point(to));
            require((picker.subject ? picker.view == Overlay::View::watching : picker.ready()) &&
                        GetCapture() != picker.rootWnd,
                    "release did not confirm the selection");
        };
        // Text can disappear independently of the button and its hit box.
        auto checkNumbers = [](Overlay& picker) {
            GdiFlush();
            for (const auto& item : picker.toolbar.items) {
                const int fps = Overlay::frameRate(item.id);
                if (item.id != Overlay::Cmd::level && !fps)
                    continue;
                auto r = item.box;
                if (!fps) {
                    if (picker.ready())
                        r.bottom = r.top + picker.u(20);
                    else {
                        r.left += picker.u(20);
                        r.right = r.left + picker.u(55);
                    }
                }
                int lit = 0;
                for (int y = r.top; y < r.bottom; y++)
                    for (int x = r.left; x < r.right; x++)
                        if (((picker.toolbar.strip.pixels[y * picker.toolbar.strip.w + x] >> 16) & 255) > 125)
                            lit++;
                require(lit >= 5, fps ? "missing frame rate text" : "missing size or timer text");
            }
        };
        auto visibleReady = [&](Overlay& picker) {
            auto veil = picker.shade.handle();
            BYTE alpha{};
            DWORD flags{};
            RECT bounds{};
            require(veil && IsWindowVisible(veil) && GetWindowRect(veil, &bounds) &&
                        EqualRect(&bounds, &picker.world),
                    "backdrop does not cover the desktop");
            require(GetLayeredWindowAttributes(veil, nullptr, &alpha, &flags) && flags == LWA_ALPHA &&
                        alpha == SelectionShade::opacity,
                    "incorrect selection tint");
            require(GetWindowLongPtrW(veil, GWL_EXSTYLE) & WS_EX_TRANSPARENT, "backdrop swallowed mouse input");
            require((GetWindowLongPtrW(picker.rootWnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) &&
                        (GetWindowLongPtrW(picker.bar, GWL_EXSTYLE) & WS_EX_TOOLWINDOW),
                    "picker added taskbar entry");
            DWORD mask = 0;
            for (HWND window : {picker.rootWnd, picker.bar, picker.tip.handle(), veil}) {
                if (!window)
                    continue;
                require(GetWindowDisplayAffinity(window, &mask) && mask == WDA_NONE, "control hidden from remote");
                if (window != picker.tip.handle())
                    require(IsWindowVisible(window), "missing selection control");
            }
            RECT b{};
            GetWindowRect(picker.rootWnd, &b);
            require(EqualRect(&b, &picker.choice), "selected window size mismatch");
            GetWindowRect(picker.bar, &b);
            require(EqualRect(&b, &picker.toolbar.barRect), "toolbar size mismatch");
            auto work = workArea(picker.choice);
            require(b.left >= work.left && b.right <= work.right && b.top >= work.top && b.bottom <= work.bottom,
                    "toolbar off screen");
            auto& data = picker.layer;
            require((data.pixels[2 * data.w + 2] & 0xffffff) == (gate::signal & 0xffffff),
                    "selection handle missing");
            // Confirm the application actually blitted the handle into its own
            // window. The off-screen surface could be correct while WM_PAINT isn't.
            UpdateWindow(picker.rootWnd);
            auto dc = GetDC(picker.rootWnd);
            auto actual = GetPixel(dc, 2, 2);
            ReleaseDC(picker.rootWnd, dc);
            constexpr auto signal = RGB((gate::signal >> 16) & 255, (gate::signal >> 8) & 255, gate::signal & 255);
            require(actual == signal, "WM_PAINT missed the handle");
            if (picker.toolbar.noticeUntil <= now()) {
                checkNumbers(picker);
                checkBarSwitch(picker);
                auto cmd = picker.wantVideo ? Overlay::Cmd::record : Overlay::Cmd::png;
                auto button = std::find_if(picker.toolbar.items.begin(), picker.toolbar.items.end(),
                                           [&](auto& item) { return item.id == cmd; });
                require(button != picker.toolbar.items.end(), "primary action missing");
                UpdateWindow(picker.bar);
                dc = GetDC(picker.bar);
                actual = GetPixel(dc, button->box.left + picker.u(5), button->box.top + picker.u(6));
                ReleaseDC(picker.bar, dc);
                require(actual == signal, "WM_PAINT missed the primary button");
            }
        };
        {
            using Cmd = Overlay::Cmd;
            owner.config = c;
            owner.seedPicker = [](Overlay& overlay) {
                overlay.sheet.resize(width(desktop()), height(desktop()));
                std::fill_n(overlay.sheet.pixels, overlay.sheet.w * overlay.sheet.h, 0xff192854);
            };
            owner.placeBubble();
            owner.trayChoice(Studio::TrayChoice::observe);
            auto observerState = [&] { return SendMessageW(host, InstanceGate::inspect, 1, 0); };
            require(owner.observer && owner.observer->selecting() && !owner.canSwitch() && visibleBubble() &&
                        observerState() == InstanceGate::selecting,
                    "observer picker hid the app or permitted nested selection");
            auto& watcher = *owner.observer;
            watcher.type.wait();
            select(watcher, {45, 60}, {979, 609});
            checkBarSwitch(watcher);
            require(!watcher.scene.window && !watcher.scene.still && !watcher.shade.handle() && !watcher.recorder &&
                        !watcher.sheet.dc && IsWindowVisible(watcher.bar) &&
                        (GetWindowLongPtrW(watcher.rootWnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT) &&
                        (GetWindowLongPtrW(watcher.bar, GWL_EXSTYLE) & WS_EX_NOACTIVATE) && owner.canSwitch() &&
                        !owner.safeToRestart() && visibleBubble(),
                    "observer did not allow live interaction with the original app");
            require(SendMessageW(host, InstanceGate::retire, 0, 0) == 2, "upgrade interrupted observer");
            owner.quitFromTray();
            owner.startObserver();
            require(!owner.closing && &watcher == owner.observer.get(), "observer replaced by a second observer");
            click(watcher, Cmd::microphone);
            click(watcher, Cmd::systemSound);
            require(watcher.config.mic && watcher.config.system && !owner.config.mic && !owner.config.system,
                    "observer changed default audio settings");
            watcher.toolbar.strip.png(dir / L"observer.png");
            click(watcher, Cmd::microphone);
            click(watcher, Cmd::systemSound);
            owner.start(false);
            require(owner.overlay && owner.overlay->selecting() && IsWindowVisible(watcher.bar) &&
                        state() == InstanceGate::selecting && observerState() == InstanceGate::selectionReady,
                    "could not use main picker under observer");
            auto& primary = *owner.overlay;
            select(primary, {160, 136}, {521, 348});
            visibleReady(primary);
            watcher.raiseObserver();
            require(IsWindowVisible(watcher.bar) && primary.scene.controls[3] == watcher.rootWnd &&
                        primary.scene.controls[4] == watcher.bar && primary.scene.controls[5] == watcher.tip.handle(),
                    "observer controls not isolated from main picker");
            // The private desktop has no display stream. Use the real rendered primary
            // toolbar as the frozen test image. Live filtering is verified by --affinity.
            watcher.frozenStart = true;
            watcher.scene.still = std::make_shared<Surface>();
            watcher.scene.still->copy(primary.toolbar.strip);
            fs::path captured;
            watcher.copyShot = [&](const fs::path& shot) { captured = shot; };
            click(watcher, Cmd::record);
            require(watcher.recorder && !watcher.config.mic && !watcher.config.system &&
                        std::none_of(watcher.keys.begin(), watcher.keys.end(), [](bool key) { return key; }),
                    "observer stole main hotkeys or audio");
            auto until = now() + second * 8;
            while (!watcher.recorder->meter.ready && !watcher.recorder->meter.finished && now() < until)
                Sleep(5);
            require(watcher.recorder->meter.ready && observerState() == InstanceGate::recording &&
                        state() == InstanceGate::selectionReady,
                    "synthetic observer recording did not start");
            {
                std::lock_guard guard(watcher.scene.lock);
                watcher.scene.latest = watcher.scene.still;
            }
            watcher.paintBar();
            checkBarSwitch(watcher);
            watcher.toolbar.strip.png(dir / L"observing.png");
            click(watcher, Cmd::png);
            primary.toolbar.strip.png(dir / L"observed-source.png");
            require(isDraft(captured) && readFile(captured) == readFile(dir / L"observed-source.png"),
                    "the observer camera missed the original toolbar");
            discard(captured);
            SendMessageW(host, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK, 0);
            require(watcher.paused() && primary.ready() && observerState() == InstanceGate::paused,
                    "session lock failed to pause observer");
            click(watcher, Cmd::pause);
            require(!watcher.paused(), "observer did not resume");
            click(watcher, Cmd::stop);
            until = now() + second * 8;
            while (!owner.observed && now() < until) {
                watcher.track();
                Sleep(5);
            }
            require(owner.observed && owner.observed->error.empty() && isDraft(owner.observed->path) &&
                        !watcher.running() && primary.ready() && !owner.result,
                    "observer stop changed the main selection");
            doc["observer"] = owner.observed->detail;
            // Never send the fixture to the desktop clipboard.
            discard(owner.observed->path);
            owner.observed->path.clear();
            owner.endObserver();
            require(!owner.observer && !primary.scene.controls[3] && !primary.scene.controls[4] &&
                        !primary.scene.controls[5],
                    "closed observer stayed in filter list");
            click(primary, Cmd::close);
            MSG pending{};
            while (PeekMessageW(&pending, host, WM_APP, 0xbfff, PM_REMOVE))
                DispatchMessageW(&pending);
            require(!owner.overlay && visibleBubble() && owner.safeToRestart(), "observer cleanup blocked launcher");
            const Binding conflict{MOD_CONTROL | MOD_SHIFT, VK_F11};
            require(conflict.bind(host, 980), "observer did not release its temporary shortcut");
            owner.trayChoice(Studio::TrayChoice::observe);
            auto& full = *owner.observer;
            full.mouse = {100, 100};
            SendMessageW(full.rootWnd, WM_KEYDOWN, VK_SPACE, 1);
            require(!full.shotKey && full.view == Overlay::View::watching, "shortcut conflict blocked the camera");
            UnregisterHotKey(host, 980);
            owner.start(true);
            auto& main = *owner.overlay;
            main.mouse = full.mouse;
            SendMessageW(main.rootWnd, WM_KEYDOWN, VK_SPACE, 1);
            full.raiseObserver();
            RECT intersection{};
            auto separate = [&] {
                require(main.ready() && EqualRect(&main.choice, &full.choice) &&
                            !IntersectRect(&intersection, &main.toolbar.barRect, &full.toolbar.barRect),
                        "observer obscured original full-screen controls");
                for (auto* picker : {&full, &main}) {
                    for (auto& item : picker->toolbar.items) {
                        if (picker->disabled(item.id))
                            continue;
                        POINT center{(item.box.left + item.box.right) / 2, (item.box.top + item.box.bottom) / 2};
                        require(picker->hit(center) >= 0 && ClientToScreen(picker->bar, &center) &&
                                    WindowFromPoint(center) == picker->bar,
                                "full-screen control unreachable");
                    }
                }
            };
            separate();
            OffsetRect(&full.toolbar.barRect, main.toolbar.barRect.left - full.toolbar.barRect.left, main.toolbar.barRect.top - full.toolbar.barRect.top);
            full.showObserver(true, &main);
            full.raiseObserver();
            separate();
            click(main, Cmd::close);
            while (PeekMessageW(&pending, host, WM_APP, 0xbfff, PM_REMOVE))
                DispatchMessageW(&pending);
            require(!owner.overlay && owner.observer && full.running() && !full.subjectBar,
                    "main cancellation interrupted observer");
            owner.trayChoice(Studio::TrayChoice::observe);
            while (PeekMessageW(&pending, host, WM_APP, 0xbfff, PM_REMOVE))
                DispatchMessageW(&pending);
            require(!owner.observer && visibleBubble(), "tray failed to end observer");
            doc["dualFullscreen"] = "independent hit targets, automatic avoidance and key conflict";
            // Exercise a stalled startup and a stalled audio packet on the isolated
            // desktop. The synthetic source has no access to a real audio endpoint.
            static std::atomic<bool> stalled, released;
            struct Stall final : Sound {
                static void wait() {
                    stalled = true;
                    const auto end = now() + 8 * second;
                    while (!released && now() < end)
                        Sleep(3);
                }
                void read(Tick, std::span<float> pcm) override {
                    wait();
                    std::fill(pcm.begin(), pcm.end(), 0.f);
                }
            };
            // The user's record key is registered across Win32 desktops.
            const auto oldKey = getBindings()[1];
            updateBinding(host, owner.bindings, 1, {MOD_CONTROL | MOD_ALT | MOD_SHIFT, VK_F23});
            owner.refreshKeys();
            for (bool startup : {true, false}) {
                stalled = released = false;
                require(owner.owned[1], "record shortcut unavailable before stall");
                owner.start(true);
                require(owner.overlay && !owner.owned[1], "failed to enter capture");
                auto& picker = *owner.overlay;
                select(picker, {110, 140}, {430, 320});
                picker.scene.window = nullptr;
                picker.scene.still = std::make_shared<Surface>(320, 180);
                std::fill_n(picker.scene.still->pixels, 320 * 180, 0xff192854);
                auto file = clipName(true);
                Settings input = c;
                input.mic = true;
                input.device = startup ? "blocked" : "late";
                picker.view = Overlay::View::recording;
                picker.recorder = std::make_unique<Recorder>();
                picker.recorder->start(picker.sceneOwner, input, file,
                    [](const string& id, bool) -> std::unique_ptr<Sound> {
                        if (id == "blocked")
                            Stall::wait();
                        return std::make_unique<Stall>();
                    });
                until = now() + 5 * second;
                while (!stalled && now() < until)
                    Sleep(3);
                require(stalled && picker.recorder->meter.ready != startup, "wrong stage for simulated stall");
                picker.requestClose();
                picker.recordingDeadline = now() - 1;
                picker.track();
                while (PeekMessageW(&pending, host, WM_APP, 0xbfff, PM_REMOVE))
                    DispatchMessageW(&pending);
                require(!owner.overlay && visibleBubble() && owner.owned[1] && !owner.safeToRestart() &&
                            SendMessageW(host, InstanceGate::retire, 0, 0) == 2,
                        "late worker blocked shortcut or allowed restart");
                owner.start(true);
                require(owner.overlay && owner.overlay->selecting(), "could not start again after timeout");
                released = true;
                until = now() + 5 * second;
                while (Recorder::finishingInBackground() && now() < until)
                    Sleep(3);
                auto saved = clips() / file.filename();
                require(!Recorder::finishingInBackground() && !owner.result && owner.overlay->selecting() &&
                            !fs::exists(file) && !fs::exists(fs::path(file).replace_extension(L".part.mp4")) &&
                            (startup ? !fs::exists(saved) : isClip(saved) && fs::file_size(saved) > 0),
                        "late completion lost media or overwrote a new session");
                owner.overlay->requestClose();
                while (PeekMessageW(&pending, host, WM_APP, 0xbfff, PM_REMOVE))
                    DispatchMessageW(&pending);
                require(owner.safeToRestart() && visibleBubble(), "retired worker did not drain");
            }
            updateBinding(host, owner.bindings, 1, oldKey);
            owner.refreshKeys();
            doc["saveRecovery"] = "startup and active stall, record key restored, late history, new picker untouched";
            owner.seedPicker = {};
        }
        // A bubble shortcut starts the picker without raising the main window.
        // Compose a before/after reference strictly from our synthetic backing
        // image and the picker surfaces. No desktop DC is read here.
        {
            owner.placeBubble();
            ShowWindow(host, SW_HIDE);
            owner.overlay = owner.makeOverlay();
            auto& picker = *owner.overlay;
            Surface sampleFrame(1100, 620);
            fixture(sampleFrame, 45, 30, false);
            picker.sheet.resize(width(desktop()), height(desktop()));
            RECT world = desktop();
            BitBlt(picker.sheet.dc, -world.left, -world.top, sampleFrame.w, sampleFrame.h, sampleFrame.dc, 0, 0,
                   SRCCOPY);
            picker.begin(true, c, [&](Result result) { owner.result = std::move(result); });
            picker.type.wait();
            select(picker, {61, 264}, {1038, 376});
            visibleReady(picker);
            for (int available : {640, 768, 960, 1024, 1280, 1440, 1920}) {
                for (float dpi : {1.f, 1.25f, 1.5f, 2.f}) {
                    auto size = picker.fitTools(available, dpi);
                    require(size.cx <= available && picker.toolbar.scale <= dpi, "toolbar extends past work area");
                    for (size_t i = 0; i < picker.toolbar.items.size(); ++i) {
                        const auto& item = picker.toolbar.items[i];
                        const auto box = item.box;
                        require(box.left >= 0 && box.right <= size.cx && box.top >= 0 && box.bottom <= size.cy,
                                "command outside toolbar");
                        if (!picker.disabled(item.id))
                            require(picker.hit(POINT{(box.left + box.right) / 2, (box.top + box.bottom) / 2}) ==
                                        int(i),
                                    "scaled command lost its hit target");
                    }
                }
            }
            picker.layout();
            visibleReady(picker);
            doc["toolbarSizes"] = 28;
            auto primary = std::find_if(picker.toolbar.items.begin(), picker.toolbar.items.end(),
                                        [](const auto& item) { return item.id == Overlay::Cmd::record; });
            require(primary != picker.toolbar.items.end(), "missing record command");
            auto beforeHint = picker.choice;
            picker.hint(int(primary - picker.toolbar.items.begin()));
            require(IsWindowVisible(picker.tip.handle()), "missing recording hint");
            SendMessageW(picker.rootWnd, WM_KEYDOWN, VK_ESCAPE, 1);
            require(!owner.result && !IsWindowVisible(picker.tip.handle()) && EqualRect(&picker.choice, &beforeHint),
                    "dismissing hint cancelled capture or changed selection");
            visibleReady(picker);
            doc["hintEscapeKeepsSelection"] = true;
            owner.update.phase = "fetching";
            owner.update.available = "9.90.1";
            owner.receiveUpdate({{"staged", "must-not-start"}});
            require(!owner.closing && owner.update.error.find("当前操作") != string::npos && !owner.result &&
                        EqualRect(&picker.choice, &beforeHint),
                    "download completion interrupted selection");
            owner.update = {};
            doc["updateKeepsSelection"] = true;
            BYTE opacity{};
            DWORD flags{};
            auto veil = picker.shade.handle();
            GetLayeredWindowAttributes(veil, nullptr, &opacity, &flags);
            LOGBRUSH brush{};
            require(GetObjectW(reinterpret_cast<HBRUSH>(GetClassLongPtrW(veil, GCLP_HBRBACKGROUND)), sizeof(brush),
                               &brush) != 0,
                    "no shade brush");
            Surface matte(1, 1), preview;
            SetPixelV(matte.dc, 0, 0, brush.lbColor);
            for (bool dim : {false, true}) {
                preview.copy(sampleFrame);
                if (dim)
                    require(AlphaBlend(preview.dc, 0, 0, preview.w, preview.h, matte.dc, 0, 0, 1, 1,
                                       {AC_SRC_OVER, 0, opacity, 0}),
                            "missing shade preview");
                auto& a = picker.choice;
                auto& b = picker.toolbar.barRect;
                BitBlt(preview.dc, a.left, a.top, width(a), height(a), picker.layer.dc, 0, 0, SRCCOPY);
                auto clip = CreateRectRgn(0, 0, 0, 0);
                GetWindowRgn(picker.bar, clip);
                OffsetRgn(clip, b.left, b.top);
                SelectClipRgn(preview.dc, clip);
                DeleteObject(clip);
                BitBlt(preview.dc, b.left, b.top, width(b), height(b), picker.toolbar.strip.dc, 0, 0, SRCCOPY);
                SelectClipRgn(preview.dc, nullptr);
                preview.png(dir / (dim ? L"outside-dimmed.png" : L"outside-original.png"));
            }
            SendMessageW(picker.rootWnd, WM_KEYDOWN, VK_ESCAPE, 0);
            require(!picker.shade.handle() && owner.result && owner.result->path.empty(),
                    "Esc left a backdrop or a capture");
            SetActiveWindow(sample);
            require(GetActiveWindow() == sample, "paste target unavailable");
            owner.endCapture();
            require(GetActiveWindow() == sample, "bubble activated over the paste target on cancel");
            GetWindowRect(host, &returned);
            require(visibleBubble() && EqualRect(&moved, &returned), "cancel did not return to the same bubble");
            require(open(true) && visibleBubble(), "repeat activation lost the bubble");
            require(open() && visibleBubble(), "could not reopen after cancel");
            ShowWindow(host, SW_HIDE);
            doc["bubbleCancel"] = true;
            SetActiveWindow(sample);
            owner.completeCopy();
            require(GetActiveWindow() == sample && visibleBubble(), "copy completion took focus or lost the bubble");
            doc["copyKeptFocus"] = true;
            require(open(), "could not reopen after auto-copy");
            ShowWindow(host, SW_HIDE);
        }
        // Drive the actual secondary HWND. No desktop input or global shortcut registration.
        {
            using Cmd = Overlay::Cmd;
            auto capture = owner.makeOverlay();
            auto& shot = *capture;
            shot.sheet.resize(width(desktop()), height(desktop()));
            std::fill_n(shot.sheet.pixels, size_t(shot.sheet.w) * shot.sheet.h, 0xff181a20);
            shot.begin(false, c, [](Result) {});
            select(shot, {30, 30}, {629, 279});
            const RECT strip = shot.toolbar.barRect;
            auto& ink = shot.scene.ink;
            if (!ink.brush.gestures)
                click(shot, Cmd::gesture);
            else
                click(shot, Cmd::pen);
            require(ink.brush.gestures && ink.active == Tool::pen, "gesture toggle did not arm pen");
            auto set = [&](Cmd property, int index, const wchar_t* preview) {
                click(shot, property);
                RECT real{};
                DWORD affinity = 1;
                require(shot.toolbar.panel == property && EqualRect(&strip, &shot.toolbar.barRect) &&
                            GetWindowRect(shot.properties, &real) && EqualRect(&real, &shot.toolbar.popupRect) &&
                            GetWindowDisplayAffinity(shot.properties, &affinity) && !affinity &&
                            (GetWindowLongPtrW(shot.properties, GWL_EXSTYLE) & WS_EX_TOOLWINDOW),
                        "property popup changed strip, taskbar or remote visibility");
                const auto area = workArea(strip);
                if (strip.bottom + shot.u(6) + height(real) <= area.bottom)
                    require(real.top > strip.bottom, "property did not prefer the free space below the strip");
                auto track = [&](int n) {
                    int pad = shot.u(24), x = pad + (width(real) - 2 * pad) * n / 4;
                    return MAKELPARAM(x, shot.u(44));
                };
                SendMessageW(shot.properties, WM_LBUTTONDOWN, MK_LBUTTON, track((index + 1) % 5));
                SendMessageW(shot.properties, WM_MOUSEMOVE, MK_LBUTTON, track(index));
                require(GetCapture() == shot.properties, "slider did not capture drag");
                if (preview)
                    shot.toolbar.popup.png(dir / preview);
                SendMessageW(shot.properties, WM_LBUTTONUP, 0, track(index));
                require(!shot.toolbar.panel && !IsWindowVisible(shot.properties) && EqualRect(&strip, &shot.toolbar.barRect),
                        "slider stayed open or moved the strip");
            };
            set(Cmd::thickness, 2, L"brush-width.png");
            set(Cmd::opacity, 1, L"brush-opacity.png");
            set(Cmd::duration, 1, L"brush-duration.png");
            require(ink.brush.width == 8 && ink.brush.opacity == 40 && ink.brush.seconds == 3,
                    "brush slider chose the wrong stop");
            set(Cmd::duration, 4, nullptr);
            auto draw = [&](std::initializer_list<POINT> path, Tool shape) {
                auto first = *path.begin(), last = *(path.end() - 1);
                SendMessageW(shot.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(first.x, first.y));
                for (auto p = path.begin() + 1; p != path.end() - 1; ++p)
                    SendMessageW(shot.rootWnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(p->x, p->y));
                require(ink.pressing && ink.strokes.back().tool == Tool::pen, "stroke snapped while drawing");
                SendMessageW(shot.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(last.x, last.y));
                require(!ink.pressing && ink.strokes.back().tool == shape, "released stroke was not recognized");
            };
            draw({{46, 169}, {80, 132}, {130, 87}, {153, 64}, {145, 92}}, Tool::arrow);
            auto ctrl = [&](BYTE key) {
                BYTE original[256]{}, held[256]{};
                require(GetKeyboardState(original), "no isolated keyboard state");
                std::copy_n(original, 256, held);
                held[VK_CONTROL] = 0x80;
                require(SetKeyboardState(held), "cannot set test modifier");
                SendMessageW(shot.rootWnd, WM_KEYDOWN, key, 1);
                require(SetKeyboardState(original), "cannot restore test modifier");
            };
            ctrl('Z');
            require(ink.strokes.back().tool == Tool::pen && ink.strokes.back().points.size() == 5,
                    "Ctrl+Z failed to restore original trace");
            click(shot, Cmd::undo);
            require(ink.strokes.empty(), "button undo did not remove stroke");
            ctrl('Y');
            require(ink.strokes.size() == 1 && ink.strokes.back().tool == Tool::pen, "Ctrl+Y skipped pen");
            click(shot, Cmd::redo);
            require(ink.strokes.back().tool == Tool::arrow, "button redo missed arrow");
            set(Cmd::opacity, 4, nullptr);
            set(Cmd::thickness, 1, nullptr);
            click(shot, Cmd::color);
            click(shot, Cmd::chooseColor, 2);
            draw({{220, 67}, {358, 71}, {353, 170}, {222, 175}, {218, 75}}, Tool::box);
            click(shot, Cmd::color);
            click(shot, Cmd::chooseColor, 3);
            draw({{489, 62}, {543, 80}, {558, 118}, {533, 156}, {490, 175}, {445, 154},
                  {419, 119}, {440, 82}, {479, 63}}, Tool::ellipse);
            require(ink.strokes.front().opacity == 40 && !ink.strokes.front().seconds &&
                        ink.strokes.front().size == 8 * ink.dpi && ink.strokes.back().opacity == 100,
                    "an earlier stroke changed after editing properties");
            shot.toolbar.strip.png(dir / L"brush-tools.png");
            shot.layer.png(dir / L"brush-shapes.png");
            click(shot, Cmd::duration);
            // Assemble the three native test surfaces, including their real rounded window regions.
            Surface preview(width(strip) + shot.u(48), shot.layer.h + shot.u(96) + shot.toolbar.strip.h +
                                                              shot.toolbar.popup.h);
            std::fill_n(preview.pixels, size_t(preview.w) * preview.h, 0xff101114);
            int barY = shot.layer.h + shot.u(44);
            BitBlt(preview.dc, (preview.w - shot.layer.w) / 2, shot.u(20), shot.layer.w, shot.layer.h,
                   shot.layer.dc, 0, 0, SRCCOPY);
            auto paintWindow = [&](HWND window, const Surface& pixels, int x, int y) {
                auto clip = CreateRectRgn(0, 0, 0, 0);
                GetWindowRgn(window, clip);
                OffsetRgn(clip, x, y);
                SelectClipRgn(preview.dc, clip);
                DeleteObject(clip);
                BitBlt(preview.dc, x, y, pixels.w, pixels.h, pixels.dc, 0, 0, SRCCOPY);
                SelectClipRgn(preview.dc, nullptr);
            };
            paintWindow(shot.bar, shot.toolbar.strip, shot.u(24), barY);
            paintWindow(shot.properties, shot.toolbar.popup, shot.u(24) + shot.toolbar.popupRect.left - strip.left,
                        barY + shot.toolbar.strip.h + shot.u(6));
            preview.png(dir / L"brush-preview.png");
            SendMessageW(shot.rootWnd, WM_KEYDOWN, VK_ESCAPE, 1);
            click(shot, Cmd::erase);
            require(ink.strokes.empty(), "clear left visible marks");
            ctrl('Z');
            require(ink.strokes.size() == 3, "clear was not undoable as a group");
            click(shot, Cmd::gesture);
            require(!ink.brush.gestures, "gesture toggle could not turn off");
            auto bottom = workArea(strip);
            shot.toolbar.customBar = true;
            OffsetRect(&shot.toolbar.barRect, 0, bottom.bottom - strip.bottom);
            shot.layout();
            click(shot, Cmd::opacity);
            require(shot.toolbar.popupRect.bottom < shot.toolbar.barRect.top &&
                        shot.toolbar.popupRect.top >= bottom.top,
                    "property hit the lower screen edge");
            SendMessageW(shot.properties, WM_RBUTTONUP, 0, 0);
            require(!IsWindowVisible(shot.properties) && shot.ready(), "right click failed to dismiss the popover");
            click(shot, Cmd::close);
            doc["brush"] = true;
        }
        // Export an odd-sized synthetic crop through the real canvas, tool
        // hit testing and PNG writer. Neither the handles nor the bar belong in it.
        {
            Result image;
            auto imagePicker = owner.makeOverlay();
            auto& shot = *imagePicker;
            shot.sheet.resize(width(desktop()), height(desktop()));
            std::fill_n(shot.sheet.pixels, size_t(shot.sheet.w) * shot.sheet.h, 0xff192854);
            shot.begin(false, c, [&](Result result) { image = std::move(result); });
            select(shot, {100, 100}, {468, 314});
            visibleReady(shot);
            click(shot, Overlay::Cmd::pen);
            colors(shot, L"palette-shot.png");
            SendMessageW(shot.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(56, 90));
            SendMessageW(shot.rootWnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(185, 90));
            SendMessageW(shot.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(288, 90));
            require(shot.scene.ink.strokes.size() == 1 && shot.scene.ink.strokes.back().color == 0x549bff,
                    "the pen did not draw in the selected color");
            click(shot, Overlay::Cmd::color);
            SendMessageW(shot.rootWnd, WM_RBUTTONUP, 0, MAKELPARAM(60, 60));
            require(shot.ready() && !shot.toolbar.panel && shot.scene.ink.active == Tool::pen &&
                        shot.scene.ink.strokes.size() == 1,
                    "dismissal discarded a marked-up selection");
            SendMessageW(shot.bar, WM_RBUTTONUP, 0, 0);
            SendMessageW(shot.rootWnd, WM_RBUTTONUP, 0, MAKELPARAM(60, 60));
            require(shot.ready() && shot.scene.ink.strokes.size() == 1 && shot.scene.ink.active == Tool::pointer,
                    "right-click cleared existing ink");
            doc["rightClickPreservesInk"] = true;
            click(shot, Overlay::Cmd::png);
            require(image.error.empty() && !image.path.empty() && image.detail["w"] == 369 &&
                        image.detail["h"] == 215,
                    "screenshot export failed");
            fs::copy_file(image.path, dir / L"annotated.png", fs::copy_options::overwrite_existing);
            fs::remove(image.path);
            require(!shot.shade.handle(), "screenshot left the desktop dimmed");
            doc["annotated"] = true;
        }
        auto confirmTwice = [](Overlay& picker, POINT q, bool firstWasSnap = false) {
            if (!firstWasSnap) {
                SendMessageW(picker.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(q.x, q.y));
                SendMessageW(picker.rootWnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(q.x + 1, q.y));
                SendMessageW(picker.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(q.x + 1, q.y));
            }
            SendMessageW(picker.rootWnd, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(q.x, q.y));
            require(picker.ready() && GetCapture() == picker.rootWnd, "completed before second release");
            SendMessageW(picker.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(q.x, q.y + 1));
        };
        for (bool snapped : {false, true}) {
            Result image;
            auto imagePicker = owner.makeOverlay();
            auto& shot = *imagePicker;
            shot.sheet.resize(width(desktop()), height(desktop()));
            std::fill_n(shot.sheet.pixels, size_t(shot.sheet.w) * shot.sheet.h, 0xff192854);
            shot.begin(false, c, [&](Result value) { image = std::move(value); });
            if (snapped) {
                shot.windows.insert(shot.windows.begin(), {sample, {100, 100, 1000, 660}});
                select(shot, {300, 300}, {300, 300});
                require(shot.target == sample, "could not snap for double click");
            } else {
                select(shot, {100, 100}, {468, 314});
                // A resize handle must not complete or paint. A single dot is
                // still committed on changing tools, even without dragging.
                confirmTwice(shot, {1, 45});
                require(shot.ready() && image.path.empty(), "edge double click finished the capture");
                auto at = MAKELPARAM(98, 72);
                click(shot, Overlay::Cmd::pen);
                SendMessageW(shot.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, at);
                SendMessageW(shot.rootWnd, WM_LBUTTONUP, 0, at);
                click(shot, Overlay::Cmd::point);
                require(shot.scene.ink.strokes.size() == 1, "single click lost its ink");
                click(shot, Overlay::Cmd::pen);
                for (bool move : {true, false}) {
                    auto count = shot.scene.ink.strokes.size();
                    SendMessageW(shot.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, at);
                    SendMessageW(shot.rootWnd, WM_LBUTTONUP, 0, at);
                    SendMessageW(shot.rootWnd, WM_LBUTTONDBLCLK, MK_LBUTTON, at);
                    if (move)
                        SendMessageW(shot.rootWnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(128, 90));
                    SendMessageW(shot.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(198, 100));
                    require(shot.ready() && shot.scene.ink.strokes.size() == count + 2 &&
                                shot.scene.ink.strokes[count].points.size() == 1 &&
                                shot.scene.ink.strokes.back().points.front().x == 98 &&
                                shot.scene.ink.strokes.back().points.back().x == 198,
                            "click and drag consumed ink");
                }
                doc["clickThenDrag"] = true;
                shot.scene.ink.strokes.resize(500);
            }
            Surface expected;
            compose(expected, *shot.scene.still, shot.scene.ink, now(), false);
            const auto reference = dir / L"before-double-click.png";
            expected.png(reference);
            confirmTwice(shot, snapped ? POINT{200, 200} : POINT{236, 147}, snapped);
            require(!shot.running() && !shot.shade.handle() && image.error.empty() && isDraft(image.path),
                    "double click did not close the selection and export a screenshot");
            require(readFile(reference) == readFile(image.path), "double click changed the exported pixels");
            discard(image.path);
        }
        doc["doubleClick"] = "fixed area, full ink history, click jitter, edge, snapped window, second release";
        {
            auto picker = owner.makeOverlay();
            auto& sheet = picker->sheet;
            auto bounds = desktop();
            sheet.resize(width(bounds), height(bounds));
            for (int y = 0; y < min<LONG>(700, bounds.bottom); ++y)
                for (int x = 0; x < min<LONG>(950, bounds.right); ++x) {
                    auto rgb = DragProbe::pixel(x, y);
                    sheet.pixels[(y - bounds.top) * sheet.w + x - bounds.left] =
                        0xff000000 | RGB(GetBValue(rgb), GetGValue(rgb), GetRValue(rgb));
                }
            Result exported;
            picker->begin(false, c, [&](Result value) { exported = std::move(value); });
            select(*picker, {160, 150}, {559, 379});
            auto w = picker->rootWnd;
            DragProbe probe{picker->choice};
            probe.sample(w);
            require(!probe.stale, "grid is wrong before adjustment");
            require(SetWindowSubclass(w, DragProbe::watch, 1, DWORD_PTR(&probe)), "cannot observe selection moves");
            auto send = [&](UINT kind, POINT at) {
                require(ScreenToClient(w, &at), "drag position unavailable");
                SendMessageW(w, kind, kind == WM_LBUTTONUP ? 0 : MK_LBUTTON, MAKELPARAM(at.x, at.y));
            };
            for (int mode : {0, 1, 2}) {
                const auto start = probe.area;
                POINT down = mode == 0 ? POINT{300, 260} : mode == 1 ? POINT{start.left + 1, start.top + 1}
                                                                     : POINT{start.right - 1, start.bottom - 1};
                send(WM_LBUTTONDOWN, down);
                POINT q{};
                for (int d : {65, -22, 50, -34, 76, 20, -45, 12}) {
                    q = {down.x + d, down.y + d / 2};
                    probe.area = start;
                    if (!mode)
                        OffsetRect(&probe.area, d, d / 2);
                    else if (mode == 1) {
                        probe.area.left += d;
                        probe.area.top += d / 2;
                    } else {
                        probe.area.right += d;
                        probe.area.bottom += d / 2;
                    }
                    send(WM_MOUSEMOVE, q);
                    require(EqualRect(&picker->choice, &probe.area), "grid drag did not follow screen coordinates");
                    require(EqualRect(&picker->scene.area, &start) && picker->scene.still->w == width(start) &&
                                picker->scene.still->h == height(start), "crop changed before release");
                    probe.sample(w, false);
                }
                send(WM_LBUTTONUP, q);
                probe.sample(w);
                require(EqualRect(&picker->scene.area, &probe.area) && !picker->adjusting,
                        "final crop did not match the preview");
                visibleReady(*picker);
            }
            RemoveWindowSubclass(w, DragProbe::watch, 1);
            doc["dragGrid"] = {{"frames", probe.frames}, {"stale", probe.stale}, {"windowMoves", probe.moves}};
            require(!probe.stale, "new selection geometry exposed stale pixels");
            require(probe.moves <= 6, "the desktop window moved with every drag event");
            auto colorAt = [&](POINT p) {
                require(ScreenToClient(w, &p), "invalid grid position");
                auto dc = GetDC(w);
                auto rgb = GetPixel(dc, p.x, p.y);
                ReleaseDC(w, dc);
                require(rgb != CLR_INVALID, "missing grid pixel");
                return rgb;
            };
            click(*picker, Overlay::Cmd::pen);
            send(WM_LBUTTONDOWN, {275, 250});
            send(WM_MOUSEMOVE, {310, 250});
            send(WM_LBUTTONUP, {365, 250});
            click(*picker, Overlay::Cmd::point);
            auto ink = picker->scene.ink.snapshot();
            const auto marked = colorAt({310, 250});
            require(marked != DragProbe::pixel(310, 250), "grid was not marked");
            send(WM_LBUTTONDOWN, {420, 300});
            send(WM_MOUSEMOVE, {448, 308});
            send(WM_MOUSEMOVE, {495, 354});
            picker->track();
            require(colorAt({310, 250}) == marked && colorAt({220, 190}) != DragProbe::pixel(220, 190) &&
                        colorAt({622, 300}) == DragProbe::pixel(622, 300), "ink moved or selection tint was stale");
            send(WM_LBUTTONUP, {495, 354});
            require(colorAt({310, 250}) == marked, "ink moved on release");
            RECT crop = probe.area;
            OffsetRect(&crop, 75 - bounds.left, 54 - bounds.top);
            Surface raw, expected;
            raw.crop(sheet, crop);
            for (auto& stroke : ink.strokes)
                for (auto& p : stroke.points) {
                    p.x -= 75;
                    p.y -= 54;
                }
            compose(expected, raw, ink, now(), false);
            auto reference = dir / L"drag-expected.png";
            expected.png(reference);
            click(*picker, Overlay::Cmd::png);
            require(isDraft(exported.path) && readFile(exported.path) == readFile(reference),
                    "drag changed the exported grid or annotation");
            discard(exported.path);
            doc["dragExport"] = true;
        }
        // A confirmed screenshot has a frozen image. Only the user's explicit
        // discard choice may release it; then honour the requested bubble mode.
        owner.overlay = owner.makeOverlay();
        owner.overlay->sheet.resize(width(desktop()), height(desktop()));
        owner.overlay->begin(false, c, [&](Result result) { owner.result = std::move(result); });
        select(*owner.overlay, {468, 314}, {100, 100});
        visibleReady(*owner.overlay);
        owner.overlay->toolbar.strip.png(dir / L"ready-shot.png");
        click(*owner.overlay, Overlay::Cmd::reselect);
        require(owner.overlay->selecting() && !IsWindowVisible(owner.overlay->bar) && !owner.overlay->shade.handle(),
                "reselect did not return to picker");
        select(*owner.overlay, {468, 314}, {100, 100});
        visibleReady(*owner.overlay);
        auto canvas = owner.overlay->rootWnd;
        auto releaseAt = [&](POINT p) {
            require(ScreenToClient(canvas, &p), "invalid release position");
            SendMessageW(canvas, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
        };
        SendMessageW(canvas, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(368, 214));
        SendMessageW(canvas, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(429, 239));
        releaseAt({529, 339});
        auto& readyShot = *owner.overlay;
        auto checkGrip = [&](Overlay& picker) {
            POINT center{width(picker.choice) / 2, height(picker.choice) / 2};
            auto hand = picker.canvasCursor(center);
            require(picker.scene.ink.active == Tool::pointer && hand && hand == picker.hands[0] &&
                        picker.canvasCursor({1, center.y}) == LoadCursorW(nullptr, IDC_SIZEWE) &&
                        picker.canvasCursor({1, 1}) == LoadCursorW(nullptr, IDC_SIZENWSE),
                    "default selection hand or resize cursors missing");
            require(ClientToScreen(picker.rootWnd, &center) && WindowFromPoint(center) == picker.rootWnd &&
                        !(GetWindowLongPtrW(picker.rootWnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT),
                    "selection center cannot take pointer input");
        };
        checkGrip(readyShot);
        SendMessageW(canvas, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(50, 50));
        require(readyShot.hands[1] && GetCursor() == readyShot.hands[1] &&
                    readyShot.hands[1] != readyShot.hands[0] && GetCapture() == canvas,
                "selection did not close the hand on press");
        SendMessageW(canvas, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(70, 80));
        require(readyShot.choice.left == 120 && readyShot.choice.top == 130, "selection did not follow pointer");
        releaseAt({170, 180});
        require(readyShot.choice.left == 120 && readyShot.choice.top == 130 && GetCursor() == readyShot.hands[0] &&
                    readyShot.scene.ink.strokes.empty() && !readyShot.edge && GetCapture() != canvas,
                "moving the ready selection failed");
        Surface hands(128, 48);
        std::fill_n(hands.pixels, 128 * 48, 0xff8292a5);
        for (int i = 0; i < 2; ++i) {
            require(DrawIconEx(hands.dc, i * 64 + 16, 8, readyShot.hands[i], 32, 32, 0, nullptr, DI_NORMAL),
                    "could not render grab cursor");
        }
        GdiFlush();
        hands.png(dir / L"grab-cursors.png");
        // Capture can be taken by another window before the button-up event.
        SendMessageW(canvas, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(50, 50));
        SendMessageW(canvas, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(64, 50));
        auto atLoss = readyShot.choice;
        ReleaseCapture();
        SendMessageW(canvas, WM_MOUSEMOVE, 0, MAKELPARAM(125, 70));
        require(EqualRect(&atLoss, &readyShot.choice) && EqualRect(&atLoss, &readyShot.scene.area) &&
                    !readyShot.adjusting && !readyShot.edge, "lost capture left a stuck grab");
        visibleReady(*owner.overlay);
        require(owner.overlay->scene.still->w == 430 && owner.overlay->scene.still->h == 240,
                "screenshot resizing failed");
        doc["shotInRelay"] = true;
        doc["shadeAlpha"] = SelectionShade::opacity;
        require(open(true) && owner.overlay->parked() && !owner.result, "confirmed screenshot was auto-discarded");
        SendMessageW(host, WM_CLOSE, 0, 0);
        require(!owner.result && owner.overlay->parked(), "window close discarded parked work");
        owner.receive({{"action", "selectionChoice"}, {"discard", true}});
        require(owner.result && owner.result->path.empty(), "discard unexpectedly generated media");
        owner.endCapture();
        require(state() == InstanceGate::bubble && IsWindowVisible(host),
                "discard did not return to bubble");
        doc["selectionDiscardRestoresBubble"] = true;
        require(open(), "could not reopen the recovered bubble");
        ShowWindow(host, SW_HIDE);
        owner.overlay = owner.makeOverlay();
        Overlay& o = *owner.overlay;
        // RegisterHotKey spans Win32 desktops. Use the same synthetic chords
        // as the CLI test, never reserve the running recorder's default keys.
        for (UINT i = 0; i < 3; ++i)
            o.bindings[i + 2] = {MOD_CONTROL | MOD_ALT | MOD_SHIFT, VK_F20 + i};
        o.sheet.resize(width(desktop()), height(desktop()));
        o.begin(true, c, [&](Result result) {
            r = std::move(result);
            called = true;
        });
        if (called)
            throw std::runtime_error("overlay failed: " + r.error);
        // The fixture is owned by the test itself, so it was correctly skipped by the PID filter.
        RECT shown = {100, 100, 1000, 660};
        o.windows.insert(o.windows.begin(), {sample, shown});
        o.choose({300, 300});
        doc["snapped"] = o.target == sample;
        if (o.target != sample)
            throw std::runtime_error("snap failed");
        o.drag = true;
        o.origin = {430, 390};
        o.choose({270, 210});
        o.drag = false;
        if (width(o.choice) != 161 || height(o.choice) != 181 || o.target)
            throw std::runtime_error("reverse drag failed");
        o.choose({300, 300});
        // Use a deterministic test image even on hosts where an inactive desktop is black.
        {
            Gdiplus::Graphics g(o.sheet.dc);
            g.Clear(0xff333844);
            Gdiplus::SolidBrush dark(0xff192854);
            g.FillRectangle(&dark, 100, 100, 900, 560);
            label(g, L"窗口选区预览", 150, 135, 240, 50, 26);
        }
        o.type.wait();
        doc["typefaces"] = o.type.loaded();
        o.mouse = {770, 410};
        o.drawSelection();
        Surface cut;
        cut.crop(o.selection, rect(0, 0, 1100, 760));
        cut.png(dir / L"select.png");
        select(o, {650, 340}, {282, 126});
        require(!o.target && width(o.choice) == 369 && height(o.choice) == 215, "fixed video selection failed");
        visibleReady(o);
        checkGrip(o);
        const auto fixed = o.choice;
        auto expectedArea = fixed;
        OffsetRect(&expectedArea, -39, 21);
        // An outlying source pixel distinguishes a new crop from a translated frozen image.
        o.sheet.pixels[(expectedArea.top - o.world.top + 16) * o.sheet.w +
                       expectedArea.left - o.world.left + 16] = 0xffca4402;
        SendMessageW(o.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(181, 100));
        SendMessageW(o.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(142, 121));
        require(EqualRect(&o.choice, &expectedArea) && EqualRect(&o.scene.area, &expectedArea) &&
                    o.scene.still->pixels[16 * o.scene.still->w + 16] == 0xffca4402 && o.scene.ink.strokes.empty(),
                "release-only video drag did not move and recrop the selection");
        visibleReady(o);
        SendMessageW(o.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(90, 80));
        SendMessageW(o.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(90, 80));
        SendMessageW(o.rootWnd, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(90, 80));
        SendMessageW(o.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(129, 59));
        require(o.ready() && !o.recorder && EqualRect(&o.choice, &fixed), "click then drag started recording");
        SendMessageW(o.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(90, 80));
        SendMessageW(o.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(o.world.left - fixed.left + 20, 112));
        require(o.choice.left == o.world.left && o.choice.top == fixed.top + 32 &&
                    width(o.choice) == 369 && height(o.choice) == 215, "one blocked axis stopped both axes");
        doc["grab"] = "default screenshot and video, live drag, recrop, quick release, double-click drag, bounds, capture loss";
        click(o, Overlay::Cmd::fps60);
        click(o, Overlay::Cmd::reselect);
        require(o.selecting(), "reselect from video did not return to the picker");
        select(o, {190, 170}, {440, 295});
        SendMessageW(o.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(80, 60));
        SendMessageW(o.rootWnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(103, 80));
        require(o.adjusting, "video selection never entered drag preview");
        SendMessageW(o.rootWnd, WM_RBUTTONUP, MK_LBUTTON, MAKELPARAM(293, 250));
        SendMessageW(o.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(293, 250));
        require(o.selecting() && !o.adjusting && !IsWindowVisible(o.bar) && !o.shade.handle(),
                "release after a cancelled drag snapped another window");
        select(o, {300, 300}, {307, 307});
        checkGrip(o);
        SendMessageW(o.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4));
        SendMessageW(o.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(33, 21));
        require(o.choice.left == 329 && o.choice.top == 317 && width(o.choice) == 8 && height(o.choice) == 8,
                "resize handles swallowed a narrow selection");
        click(o, Overlay::Cmd::reselect);
        select(o, {300, 300}, {300, 300});
        require(o.target == sample && o.follow, "window was not snapped before dragging");
        SendMessageW(o.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(200, 200));
        SendMessageW(o.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(178, 188));
        require(!o.target && !o.scene.window && !o.follow && o.choice.left == 78 && o.choice.top == 88 &&
                    width(o.choice) == 900 && height(o.choice) == 560, "drag did not detach from the snapped window");
        click(o, Overlay::Cmd::reselect);
        select(o, {300, 300}, {300, 300});
        require(o.target == sample && o.scene.window == sample && o.config.fps == 60,
                "click selection lost the target or fps");
        // The test window disappears before the first frame. A failed start
        // must give the user a visible, operable original selection, including ink.
        require(!o.config.mic && !o.config.system, "unexpected audio device request");
        click(o, Overlay::Cmd::pen);
        SendMessageW(o.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(60, 65));
        SendMessageW(o.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(132, 160));
        ShowWindow(sample, SW_HIDE);
        click(o, Overlay::Cmd::record);
        auto deadline = now() + 6 * second;
        while (o.recorder && now() < deadline) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                DispatchMessageW(&msg);
            Sleep(2);
        }
        require(!called && !o.recorder && o.ready() && !o.toolbar.notice.empty() && o.scene.ink.strokes.size() == 1 &&
                    o.config.fps == 60 && EqualRect(&o.choice, &shown),
                "failed start lost the selection, options or ink");
        visibleReady(o);
        click(o, Overlay::Cmd::undo, -1, true);
        require(o.scene.ink.strokes.size() == 1, "notice dismissal leaked a click");
        click(o, Overlay::Cmd::undo);
        require(o.scene.ink.strokes.empty(), "restored toolbar not operable");
        doc["startFailureRecovered"] = true;
        ShowWindow(sample, SW_SHOWNOACTIVATE);
        if (called)
            throw std::runtime_error("overlay confirm failed: " + r.error);
        DWORD mask = 0;
        require(GetWindowDisplayAffinity(o.rootWnd, &mask) && mask == WDA_NONE, "ready canvas hidden from remote");
        require(GetWindowDisplayAffinity(o.bar, &mask) && mask == WDA_NONE, "ready toolbar hidden from remote");
        require(!(GetWindowLongPtrW(o.rootWnd, GWL_EXSTYLE) & WS_EX_LAYERED), "ready canvas is not opaque");
        doc["readyInRelay"] = true;
        if (!o.disabled(Overlay::Cmd::undo) || !o.disabled(Overlay::Cmd::erase))
            throw std::runtime_error("Empty canvas should disable undo and erase");
        visibleReady(o);
        require(o.handleAt({0, 0}) == 5 && o.handleAt({899, 559}) == 10, "drag handles missing");
        for (auto cmd : {Overlay::Cmd::fps30, Overlay::Cmd::fps15, Overlay::Cmd::fps60, Overlay::Cmd::fps45}) {
            click(o, cmd);
            require(o.config.fps == Overlay::frameRate(cmd), "frame-rate button did not apply");
        }
        click(o, Overlay::Cmd::microphone);
        click(o, Overlay::Cmd::systemSound);
        require(o.config.mic && o.config.system, "recording options did not toggle");
        checkNumbers(o);
        o.toolbar.strip.png(dir / L"ready.png");
        colors(o, L"palette-ready.png");
        click(o, Overlay::Cmd::color);
        click(o, Overlay::Cmd::chooseColor, 0);
        o.layer.png(dir / L"ready-canvas.png");
        click(o, Overlay::Cmd::systemSound);
        click(o, Overlay::Cmd::microphone);
        require(!o.config.mic && !o.config.system && c.fps == 15, "test must never open a real audio device");
        doc["oneTakeFps"] = o.config.fps;
        require(state() == InstanceGate::selectionReady, "missing ready selection");
        o.action(Overlay::Cmd::pen);
        o.scene.ink.begin({60, 75}, 0xff8235);
        o.scene.ink.move({190, 156});
        o.scene.ink.end(now());
        auto* still = o.scene.still.get();
        require(open(true) && o.parked() && state() == InstanceGate::reviewing && IsWindowVisible(host) &&
                    !IsWindowVisible(o.rootWnd) && !IsWindowVisible(o.bar) && !o.shade.handle(),
                "confirmed selection blocked the launcher");
        require(!owner.activate(token()), "another conversation took a parked selection");
        require(open() && o.parked() && o.scene.ink.strokes.size() == 1, "repeat launch lost selection");
        owner.receive({{"action", "selectionChoice"}, {"discard", false}});
        require(!o.parked() && !IsWindowVisible(host) && IsWindowVisible(o.rootWnd) && IsWindowVisible(o.bar) &&
                    o.scene.still.get() == still && o.scene.ink.strokes.size() == 1,
                "resume lost the image or ink");
        visibleReady(o);
        o.action(Overlay::Cmd::undo);
        doc["launcherRestored"] = true;
        o.action(Overlay::Cmd::freeze);
        DestroyWindow(sample);
        sample = nullptr;
        confirmTwice(o, {204, 108});
        require(o.recorder && o.scene.ink.strokes.empty(), "double click did not start video cleanly");
        doc["doubleClickRecord"] = true;
        require(!o.shade.handle(), "backdrop not removed before recording");
        require(o.config.fps == 45 && !o.config.system && !o.config.mic, "pre-flight choices lost");
        auto started = now();
        int step = 0;
        while (!called && now() - started < second * 8) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (called)
                break;
            if (o.recorder && o.recorder->meter.ready) {
                auto elapsed = now() - started;
                if (step == 0) {
                    require(GetWindowDisplayAffinity(o.rootWnd, &mask) && mask == WDA_NONE,
                            "live overlay hidden from remote");
                    require(GetWindowDisplayAffinity(o.bar, &mask) && mask == WDA_NONE,
                            "live toolbar hidden from remote");
                    require(GetWindowLongPtrW(o.rootWnd, GWL_EXSTYLE) & WS_EX_LAYERED, "live overlay is not layered");
                    doc["layered"] = true;
                    require(o.keys[0] && o.keys[1] && o.keys[2], "synthetic recording keys unavailable");
                    doc["isolatedRecordingKeys"] = true;
                    auto recorder = o.recorder.get();
                    ShowWindow(o.bar, SW_HIDE);
                    require(open(true) && state() == InstanceGate::recording && !IsWindowVisible(host) &&
                                IsWindowVisible(o.bar) && o.recorder.get() == recorder,
                            "wake interrupted recording");
                    o.action(Overlay::Cmd::pen);
                    checkNumbers(o);
                    o.toolbar.strip.png(dir / L"recording.png");
                    colors(o, L"palette-live.png");
                    o.notify("部分快捷键已被占用，可使用工具条");
                    o.toolbar.strip.png(dir / L"live-notice.png");
                    for (const auto& item : o.toolbar.items) {
                        if (item.id == Overlay::Cmd::pause || item.id == Overlay::Cmd::stop ||
                            item.id == Overlay::Cmd::freeze)
                            require(o.hit({item.box.left + 1, item.box.top + 1}) >= 0,
                                    "live notice obscured recording controls");
                    }
                    click(o, Overlay::Cmd::color, -1, true);
                    require(!o.toolbar.panel && !o.toolbar.noticeUntil, "notice dismissal activated the covered palette");
                    doc["noticeKeepsStop"] = true;
                    SendMessageW(o.rootWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(140, 150));
                    SendMessageW(o.rootWnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(460, 280));
                    SendMessageW(o.rootWnd, WM_LBUTTONUP, 0, MAKELPARAM(460, 280));
                    step++;
                } else if (step == 1 && elapsed > second / 2) {
                    if (o.disabled(Overlay::Cmd::undo) || o.disabled(Overlay::Cmd::erase))
                        throw std::runtime_error("Drawing did not enable editing");
                    o.action(Overlay::Cmd::pause);
                    require(open() && state() == InstanceGate::paused && o.scene.paused && !IsWindowVisible(host),
                            "wake resumed paused video");
                    doc["recordingRestored"] = true;
                    require(o.scene.ink.strokes.size() == 1 && o.scene.ink.strokes.front().color == 0x549bff,
                            "wrong live ink");
                    for (const auto& item : o.toolbar.items) {
                        if (item.id == Overlay::Cmd::color || item.id == Overlay::Cmd::erase ||
                            item.id == Overlay::Cmd::freeze) {
                            require(o.disabled(item.id) && o.hit({item.box.left + 1, item.box.top + 1}) < 0,
                                    "inactive tool still interactive");
                        }
                    }
                    o.toolbar.strip.png(dir / L"paused.png");
                    doc["palette"] = true;
                    o.action(Overlay::Cmd::erase);
                    o.action(Overlay::Cmd::freeze);
                    if (!o.scene.paused || !o.scene.still || o.scene.ink.strokes.size() != 1)
                        throw std::runtime_error("paused ink was changed");
                    step++;
                } else if (step == 2 && elapsed > second * 3 / 4) {
                    o.action(Overlay::Cmd::pause);
                    require(!o.scene.paused, "manual unpause failed");
                    o.pauseForLock();
                    o.pauseForLock();
                    require(o.scene.paused, "a repeated lock event resumed the recording");
                    doc["lockPause"] = true;
                    step++;
                } else if (step == 3 && elapsed > second * 9 / 10) {
                    require(o.scene.paused, "capture resumed without user action");
                    o.action(Overlay::Cmd::pause);
                    require(!o.scene.paused, "could not manually resume after lock");
                    step++;
                } else if (step == 4 && elapsed > second * 13 / 10) {
                    o.action(Overlay::Cmd::stop);
                    step++;
                }
            }
            Sleep(4);
        }
        require(step == 5, "not all recording controls were exercised");
        if (!called || !r.error.empty() || r.path.empty())
            throw std::runtime_error("overlay handoff failed: " + r.error);
        doc["capture"] = r.detail;
        doc["handedOff"] = true;
        auto saved = dir / (wide(token()) + L".mp4");
        fs::copy_file(r.path, saved);
        fs::remove(r.path);
        doc["capture"]["file"] = utf8(saved.native());
        owner.overlay.reset();
        // The test desktop has no live source. Freeze a uniform image, operate
        // the real bar and check the encoded result separately in measure_media.
        for (bool preEnabled : {false, true}) {
            using Cmd = Overlay::Cmd;
            Result movie;
            auto take = owner.makeOverlay();
            auto& picker = *take;
            picker.bindings = {};
            picker.sheet.resize(width(desktop()), height(desktop()));
            std::fill_n(picker.sheet.pixels, size_t(picker.sheet.w) * picker.sheet.h, 0xffc1d7e8);
            Settings settings = c;
            settings.cursor = settings.follow = settings.mic = settings.system = false;
            picker.begin(true, settings, [&](Result result) { movie = std::move(result); });
            const auto work = workArea(rect(100, 100, 1, 1));
            const auto left = work.left + (width(work) - 512) / 2, top = work.top + (height(work) - 288) / 2;
            select(picker, {left, top}, {left + 511, top + 287});
            visibleReady(picker);
            auto toggle = [&](bool on) {
                click(picker, Cmd::includeBar);
                checkBarSwitch(picker, on);
            };
            toggle(true);
            picker.toolbar.strip.png(dir / L"toolbar-ready-on.png");
            if (!preEnabled)
                toggle(false);
            click(picker, Cmd::freeze);
            require(picker.frozenStart && picker.scene.still && !picker.scene.window && !picker.config.mic &&
                        !picker.config.system && !picker.config.cursor,
                    "toolbar test must record only the synthetic image");
            click(picker, Cmd::record);
            require(picker.recorder && picker.scene.still && width(picker.toolbar.barRect) > width(picker.choice),
                    "test needs a recording narrower than its toolbar");
            auto dragOutside = [&](bool above) {
                auto box = picker.toolbar.items.front().box;
                POINT grip{(box.left + box.right) / 2, (box.top + box.bottom) / 2};
                const auto start = MAKELPARAM(grip.x, grip.y);
                const auto y = above ? work.top + 2 : work.bottom - height(picker.toolbar.barRect) - 2;
                SendMessageW(picker.bar, WM_LBUTTONDOWN, MK_LBUTTON, start);
                SendMessageW(picker.bar, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(grip.x, y - picker.toolbar.barRect.top + grip.y));
                SendMessageW(picker.bar, WM_LBUTTONUP, 0, start);
                RECT actual{};
                require(picker.toolbar.customBar && GetWindowRect(picker.bar, &actual) && EqualRect(&actual, &picker.toolbar.barRect) &&
                            (above ? actual.bottom <= picker.choice.top : actual.top >= picker.choice.bottom),
                        "could not drag toolbar outside the selected area");
            };
            auto hold = [&] {
                const auto target = picker.recorder->meter.elapsed.load() + second * 3 / 5;
                const auto timeout = now() + 8 * second;
                while (picker.recorder && picker.running() && picker.recorder->meter.elapsed < target && now() < timeout) {
                    picker.track();
                    Sleep(5);
                }
                require(picker.recorder && picker.running() && picker.recorder->meter.elapsed >= target,
                        "toolbar recording stalled");
            };
            checkBarSwitch(picker, preEnabled);
            if (preEnabled) {
                hold();
                click(picker, Cmd::color);
                auto chip = std::find_if(picker.toolbar.items.begin(), picker.toolbar.items.end(),
                                         [](const auto& item) { return item.id == Cmd::chooseColor && item.sample == 3; });
                require(chip != picker.toolbar.items.end(), "missing swatch");
                picker.hint(int(chip - picker.toolbar.items.begin()));
                require(IsWindowVisible(picker.tip.handle()), "palette hint did not appear");
                hold();
                click(picker, Cmd::chooseColor, 3);
                hold();
                toggle(false);
                hold();
            } else {
                dragOutside(true);
                hold();
                toggle(true);
                picker.toolbar.strip.png(dir / L"toolbar-live-on.png");
                hold();
                dragOutside(false);
                hold();
                toggle(false);
                click(picker, Cmd::pause);
                toggle(true);
                toggle(false);
                require(picker.paused(), "changing the toolbar setting resumed a paused recording");
                click(picker, Cmd::pause);
                hold();
            }
            click(picker, Cmd::stop);
            const auto timeout = now() + 8 * second;
            while (picker.running() && now() < timeout) {
                picker.track();
                Sleep(5);
            }
            require(!picker.running() && movie.error.empty() && isDraft(movie.path),
                    "toolbar recording did not finalize");
            const auto path = dir / (preEnabled ? L"toolbar-palette.mp4" : L"toolbar-toggle.mp4");
            fs::copy_file(movie.path, path, fs::copy_options::overwrite_existing);
            discard(movie.path);
            auto& report = doc[preEnabled ? "toolbarPalette" : "toolbarToggle"];
            report = movie.detail;
            report["file"] = utf8(path.native());
        }
        owner.routeKeys(Studio::KeyMode::offline);
        DestroyWindow(host);
        checkRecordingAudio(dir, doc);
    }
};
} // namespace cf

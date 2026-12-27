#pragma once
#include "recorder.h"
#include "window_capture.h"
#include <wtsapi32.h>
#include "region_capture.h"
#include "overlay.h"
#include <roapi.h>
namespace cf {
static LRESULT CALLBACK paintSample(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg != WM_PAINT)
        return DefWindowProcW(hwnd, msg, wp, lp);
    PAINTSTRUCT ps{};
    auto dc = BeginPaint(hwnd, &ps);
    RECT r{};
    GetClientRect(hwnd, &r);
    {
        Gdiplus::Graphics g(dc);
        int hue = GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        g.Clear(hue == 0 ? 0xff13579a : hue == 1 ? 0xff25ae72 : 0xffe74a37);
        label(g, L"CueFrame   /   WGC", 0, 0, width(r), height(r), 24, 0xfff4f1eb, true);
    }
    EndPaint(hwnd, &ps);
    return 0;
}
inline void nativeWindowTest(const fs::path& dir, json& info) {
    // Only this test window is targeted, at the bottom of Z order, with no input focus.
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = paintSample;
    wc.lpszClassName = L"CueFrame.RecorderFixture";
    wc.hInstance = GetModuleHandleW(nullptr);
    RegisterClassExW(&wc);
    auto area = desktop();
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    area = mi.rcMonitor;
    HWND window = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"CueFrame: sample", WS_POPUP,
                                  area.left + 120, area.top + 120, 384, 216, nullptr, nullptr, wc.hInstance, nullptr);
    require(window != nullptr, "fixture window not available");
    RECT size{};
    GetWindowRect(window, &size);
    require(width(size) == 384, "fixture placement failed");
    SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateWindow(window);
    DwmFlush();
    Settings config;
    config.mic = config.system = false;
    config.maxEdge = 0;
    config.fps = 30;
    auto source = std::make_shared<Scene>();
    auto& scene = *source;
    scene.window = window;
    require(windowBox(window, scene.area), "fixture has no bounds");
    auto movie = dir / (wide(token()) + L".mp4");
    Recorder capture;
    capture.start(source, config, movie);
    auto pump = [&](int ms) {
        auto end = now() + ms * 10000LL;
        do {
            MSG m{};
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            if (capture.meter.finished)
                break;
            RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            Sleep(2);
        } while (now() < end);
    };
    for (int i = 0; i < 70 && !capture.meter.ready && !capture.meter.finished; ++i)
        pump(60);
    if (capture.meter.ready) {
        pump(490);
        {
            std::lock_guard guard(scene.lock);
            scene.still = scene.latest;
        }
        SetWindowLongPtrW(window, GWLP_USERDATA, 1);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        pump(350);
        {
            std::lock_guard guard(scene.lock);
            scene.ink.active = Tool::box;
            scene.ink.begin({90, 90}, 0xffcc43);
            scene.ink.move({350, 180});
            scene.ink.end(now());
        }
        pump(450);
        {
            std::lock_guard guard(scene.lock);
            scene.still.reset();
            scene.ink.strokes.clear();
        }
        pump(550);
        scene.paused = true;
        pump(340);
        scene.paused = false;
        pump(410);
        SetWindowLongPtrW(window, GWLP_USERDATA, 2);
        SetWindowPos(window, nullptr, area.left + 128, area.top + 128, 320, 180, SWP_NOACTIVATE | SWP_NOZORDER);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        {
            std::lock_guard guard(scene.lock);
            windowBox(window, scene.area);
        }
        pump(490);
        ShowWindow(window, SW_SHOWMINNOACTIVE);
        pump(180);
        require(scene.paused, "minimizing did not pause recording");
        ShowWindow(window, SW_SHOWNOACTIVATE);
        SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        scene.paused = false;
        pump(260);
    }
    DestroyWindow(window);
    pump(180);
    capture.stop();
    capture.join();
    info = capture.report.describe();
    require(capture.report.targetClosed && capture.report.error.empty() && capture.report.frames > 30 &&
                fs::is_regular_file(capture.report.file) && info["warning"] == "" && info["targetClosed"] == true,
            "closing the recorded window must finalize a usable movie without an error");
}
} // namespace cf

namespace cf {
// Check an 8x8 square in a disposable pair of synthetic swatches. No desktop
// images, audio or input events are saved by this check.
inline void checkSurfaceExclusion(json& doc) {
    LPWSTR details = nullptr;
    DWORD bytes = 0;
    if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, &details,
                                    &bytes)) {
        auto info = reinterpret_cast<WTSINFOEXW*>(details);
        bool locked = bytes >= sizeof(*info) && info->Level == 1 &&
                      info->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
        WTSFreeMemory(details);
        require(!locked, "Windows session locked; exclusion check requires a visible test surface");
    }
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    RECT tile = rect(work.left + 200, work.top + 220, 48, 48);
    struct Owned {
        HWND root, cover;
        ~Owned() {
            if (cover)
                DestroyWindow(cover);
            if (root)
                DestroyWindow(root);
        }
    } pair{};
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"CueFrame.TestSwatch";
    wc.hInstance = GetModuleHandleW(nullptr);
    RegisterClassW(&wc);
    auto make = [&](HWND owner) {
        return CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP,
                               tile.left, tile.top, 48, 48, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    };
    pair.root = make(nullptr);
    pair.cover = make(pair.root);
    require(pair.root && pair.cover, "no test swatch");
    auto show = [](HWND hwnd) {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            DispatchMessageW(&message);
        DwmFlush();
    };
    show(pair.root);
    // Avoid fixed-position overlays. Never sample anything until every pixel
    // in the test patch belongs to the correct synthetic window.
    auto ownsPatch = [&](HWND owner) {
        for (int y = 20; y < 28; ++y)
            for (int x = 20; x < 28; ++x)
                if (WindowFromPoint({tile.left + x, tile.top + y}) != owner)
                    return false;
        return true;
    };
    int relocations = 0;
    for (auto p : {POINT{work.right - 190, work.top + 200}, POINT{work.left + 75, work.bottom - 200},
                   POINT{work.right - 168, work.bottom - 165}}) {
        if (ownsPatch(pair.root))
            break;
        tile = rect(p.x, p.y, 48, 48);
        SetWindowPos(pair.root, HWND_TOPMOST, p.x, p.y, 48, 48, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        DwmFlush();
        ++relocations;
    }
    doc["relocations"] = relocations;
    UpdateWindow(pair.root);
    RECT area{0, 0, 48, 48};
    auto dc = GetDC(pair.root);
    auto underlayBrush = CreateSolidBrush(RGB(33, 172, 101));
    FillRect(dc, &area, underlayBrush);
    DeleteObject(underlayBrush);
    ReleaseDC(pair.root, dc);
    GdiFlush();
    DwmFlush();
    Surface patch;
    auto green = [&]() {
        POINT point{tile.left + 24, tile.top + 24};
        auto expected = IsWindowVisible(pair.cover) ? pair.cover : pair.root;
        auto w = WindowFromPoint(point);
        for (int attempt = 0; attempt < 20 && w != expected; ++attempt) {
            DwmFlush();
            Sleep(8);
            w = WindowFromPoint(point);
        }
        RECT q{};
        GetWindowRect(pair.root, &q);
        DWORD cloaked = 0;
        DwmGetWindowAttribute(expected, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        doc["checks"].push_back({{"visible", bool(IsWindowVisible(pair.root))},
                                 {"hit", w != nullptr},
                                 {"iconic", IsIconic(expected) != 0},
                                 {"cloaked", cloaked},
                                 {"enabled", IsWindowEnabled(expected) != 0},
                                 {"topmost", bool(GetWindowLongPtrW(expected, GWL_EXSTYLE) & WS_EX_TOPMOST)},
                                 {"desktop", w == GetDesktopWindow()},
                                 {"owned", w == pair.root || w == pair.cover},
                                 {"pointInside", bool(PtInRect(&q, point))},
                                 {"covered", bool(IsWindowVisible(pair.cover))}});
        require(w == expected && !cloaked && ownsPatch(expected), "fixture occluded");
        patch.grab(rect(point.x - 4, point.y - 4, 8, 8));
        auto v = patch.pixels[27];
        return ((v >> 8) & 255) > 120 && ((v >> 16) & 255) < 80;
    };
    // Hit testing may become current before DWM has presented a test tile.
    // Wait for each externally visible color transition, not a fixed number
    // of compositor flushes. Keep the recording and its eight frames untimed
    // by this helper: every frame must pass its original color assertions.
    auto awaitTile = [&](const char* stage, HWND expected, uint32_t color) {
        const auto started = now();
        int samples = 0;
        do {
            DwmFlush();
            require(ownsPatch(expected), "synthetic tile covered before presentation");
            patch.grab(rect(tile.left + 20, tile.top + 20, 8, 8));
            ++samples;
            if ((patch.pixels[27] & 0xffffff) == color) {
                doc["tiles"][stage] = {{"elapsedMs", (now() - started) * 1000 / second}, {"samples", samples}};
                return;
            }
            Sleep(8);
        } while (now() - started < second);
        throw std::runtime_error(string("test tile not presented: ") + stage);
    };
    awaitTile("initial", pair.root, 0x21ac65);
    require(green(), "test swatch unavailable");
    // Use a second opaque swatch as the selected area. Only sample 8x8
    // verified fixture pixels: half inside the canvas, half in the dimmed area.
    {
        Owned selection{make(nullptr), nullptr};
        require(selection.root, "could not create a synthetic selection");
        SetWindowPos(selection.root, HWND_TOPMOST, tile.left + 24, tile.top + 12, 16, 24, SWP_NOACTIVATE);
        show(selection.root);
        HDC panel = GetDC(selection.root);
        auto redBrush = CreateSolidBrush(RGB(231, 64, 42));
        FillRect(panel, &area, redBrush);
        DeleteObject(redBrush);
        ReleaseDC(selection.root, panel);
        GdiFlush();
        auto sample = [&]() {
            for (int y = 20; y < 28; ++y)
                for (int x = 20; x < 28; ++x)
                    require(WindowFromPoint({tile.left + x, tile.top + y}) == (x < 24 ? pair.root : selection.root),
                            "unexpected window or non-transparent backdrop over the test tile");
            patch.grab(rect(tile.left + 20, tile.top + 20, 8, 8));
        };
        // DwmFlush can return while the captured desktop still contains the
        // previous green tile. Establish a red/green baseline before tinting,
        // then wait only for a frame change. Keep all pixel checks exact.
        auto waitForFrame = [&](const char* stage, auto changed) {
            auto started = now();
            do {
                DwmFlush();
                sample();
                const auto outside = patch.pixels[25] & 0xffffff, inside = patch.pixels[30] & 0xffffff;
                doc["presentation"][stage] = {
                    {"outside", outside}, {"inside", inside}, {"elapsedMs", (now() - started) * 1000 / second}};
                if (changed(outside, inside))
                    return;
                Sleep(8);
            } while (now() - started < second);
            throw std::runtime_error(string("fixture frame not presented: ") + stage);
        };
        waitForFrame("baseline", [](auto a, auto b) { return a == 0x21ac65 && b == 0xe7402a; });
        SelectionShade shade;
        shade.showBehind(selection.root, tile);
        require(IsWindowVisible(shade.handle()), "no backdrop");
        DwmFlush();
        DwmFlush();
        waitForFrame("tint", [](auto a, auto) { return a != 0x21ac65; });
        auto outside = patch.pixels[25] & 0xffffff, inside = patch.pixels[30] & 0xffffff;
        doc["shade"] = {{"outside", outside}, {"inside", inside}};
        require(inside == 0xe7402a, "the selected area was dimmed");
        const auto expected = (172 * (255 - SelectionShade::opacity) + 11 * SelectionShade::opacity) / 255;
        require(abs(int((outside >> 8) & 255) - expected) <= 3, "outside did not darken by the picker opacity");
        shade.reset();
        DwmFlush();
        DwmFlush();
        waitForFrame("restore", [outside](auto a, auto) { return a != outside; });
        require((patch.pixels[30] & 0xffffff) == 0xe7402a, "selection changed during backdrop release");
        doc["shade"]["restored"] = patch.pixels[25] & 0xffffff;
        require((patch.pixels[25] & 0xffffff) == 0x21ac65, "backdrop lingered after release");
    }
    // Cover the same Windows area with a normal, visible overlay.
    SetWindowLongPtrW(pair.cover, GWL_EXSTYLE, GetWindowLongPtrW(pair.cover, GWL_EXSTYLE) | WS_EX_LAYERED);
    POINT at{tile.left, tile.top}, zero{};
    SIZE dim{48, 48};
    Surface red(48, 48);
    std::fill_n(red.pixels, 48 * 48, 0xffff2222);
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    require(UpdateLayeredWindow(pair.cover, nullptr, &at, &dim, red.dc, &zero, 0, &blend, ULW_ALPHA), "no layer");
    show(pair.cover);
    DwmFlush();
    DwmFlush();
    awaitTile("overlay", pair.cover, 0xff2222);
    require(!green() && ((patch.pixels[27] >> 16) & 255) > 180, "prepared overlay missing from remote image");
    doc["visibleInRelay"] = true;
    // Match the live topology: a layered drawing canvas, an ordinary
    // tool strip and its hidden tooltip. Capture only the verified 8x8
    // swatch. The test crops no other part of the desktop.
    HWND toolbar = make(pair.cover), tip = make(toolbar);
    require(toolbar && tip, "toolbar fixture missing");
    auto paint = [&](HWND window, COLORREF color) {
        auto target = GetDC(window);
        auto brush = CreateSolidBrush(color);
        FillRect(target, &area, brush);
        DeleteObject(brush);
        ReleaseDC(window, target);
        GdiFlush();
        DwmFlush();
    };
    show(toolbar);
    paint(toolbar, RGB(255, 135, 62));
    auto region = rect(at.x + 20, at.y + 20, 8, 8);
    awaitTile("toolbar", toolbar, 0xff873e);
    require(ownsPatch(toolbar), "toolbar fixture occluded");
    patch.grab(region);
    doc["remoteToolbarRGB"] = patch.pixels[27] & 0xffffff;
    require(((patch.pixels[27] >> 16) & 255) > 200 && ((patch.pixels[27] >> 8) & 255) > 90,
            "toolbar absent from desktop capture");
    {
        std::atomic<bool> finished = false;
        string failure;
        std::array<uint32_t, 8> pixels{};
        auto file = executable().parent_path() / L"check" / (wide(token()) + L".mp4");
        doc["file"] = utf8(file.native());
        std::jthread worker([&]() {
            auto hr = RoInitialize(RO_INIT_MULTITHREADED);
            try {
                Settings settings;
                settings.mic = settings.system = settings.cursor = false;
                settings.fps = 30;
                Report report;
                Monitor meter;
                Timeline timeline(settings, file, 256, 256, nullptr, nullptr, report, meter, false);
                std::array<HWND, 3> exclude{pair.cover, toolbar, tip};
                {
                    RegionCapture odd(rect(region.left, region.top, 7, 5), exclude);
                    Surface uneven;
                    require(ownsPatch(toolbar), "fixture occluded during odd-sized capture");
                    odd.read(uneven);
                    require(uneven.w == 7 && uneven.h == 5 && (uneven.pixels[34] & 0xffffff) == 0x21ac65,
                            "odd-size source mismatch");
                }
                RegionCapture capture(region, exclude);
                Surface result, scaled(256, 256);
                Ink ink;
                auto t = now();
                for (size_t i = 0; i < pixels.size(); ++i) {
                    if (i == 4) {
                        paint(pair.root, RGB(21, 68, 189));
                        DwmFlush();
                        ink.active = Tool::box;
                        ink.begin({38, 38}, 0xff573e);
                        ink.move({218, 218});
                        ink.end(t);
                    }
                    require(ownsPatch(toolbar), "fixture occluded during filtered capture");
                    capture.read(result);
                    pixels[i] = result.pixels[27] & 0xffffff;
                    scaled.fit(result);
                    timeline.write(t + Tick(i) * second / settings.fps, scaled, ink);
                }
                timeline.finish();
            } catch (const std::exception& e) {
                failure = e.what();
            }
            if (SUCCEEDED(hr))
                RoUninitialize();
            finished = true;
        });
        while (!finished) {
            MSG m{};
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
                DispatchMessageW(&m);
            Sleep(1);
        }
        worker.join();
        doc["filteredRGB"] = pixels;
        if (!failure.empty())
            throw std::runtime_error(failure);
        for (size_t i = 0; i < 4; i++) {
            auto a = pixels[i], b = pixels[i + 4];
            require(((a >> 8) & 255) > 120 && ((a >> 16) & 255) < 80, "filter included controls");
            require((b & 255) > 130 && ((b >> 16) & 255) < 80, "filter did not follow the source");
        }
        require(ownsPatch(toolbar), "toolbar moved after filter");
        patch.grab(region);
        require(((patch.pixels[27] >> 16) & 255) > 200 && ((patch.pixels[27] >> 8) & 255) > 90,
                "filter affected the external feed");
        doc["privateFilter"] = true;
    }
    // Two recording workers share one desktop. The observer sees the main UI,
    // the main recording sees neither UI, and closing either sampler must leave
    // the other's filter and Magnification runtime intact.
    auto observerFile = executable().parent_path() / L"check" / (wide(token()) + L".mp4");
    doc["observerFile"] = utf8(observerFile.native());
    for (bool observerStopsFirst : {true, false}) {
        Owned observer{make(nullptr), nullptr};
        require(observer.root, "no observer canvas");
        observer.cover = make(observer.root);
        require(observer.cover, "no observer toolbar");
        HWND hint = make(observer.cover);
        require(hint, "no observer hint");
        show(observer.root);
        paint(observer.root, RGB(224, 16, 177));
        show(observer.cover);
        const std::array<HWND, 6> tools{pair.cover, toolbar, tip, observer.root, observer.cover, hint};
        auto covers = [&](HWND h) {
            RECT r{};
            DWORD pid{};
            return GetWindowThreadProcessId(h, &pid) && pid == GetCurrentProcessId() && IsWindowVisible(h) &&
                   GetWindowRect(h, &r) && r.left <= region.left && r.top <= region.top && r.right >= region.right &&
                   r.bottom >= region.bottom;
        };
        struct Lane {
            std::atomic<int> stage{-1};
            std::atomic<bool> done{false};
            string error;
            vector<uint32_t> samples;
        } mainLane, observerLane;
        std::atomic<int> requested{0};
        auto run = [&](std::stop_token stop, bool observing) {
            auto& lane = observing ? observerLane : mainLane;
            auto hr = RoInitialize(RO_INIT_MULTITHREADED);
            try {
                check(hr, "duplex worker startup failed");
                RegionCapture capture(region, std::span<const HWND>(tools).subspan(observing ? 3 : 0));
                Surface result, scaled(256, 256);
                Settings settings;
                settings.mic = settings.system = settings.cursor = false;
                settings.fps = 30;
                Report report;
                Monitor meter;
                std::optional<Timeline> movie;
                if (observing && !observerStopsFirst)
                    movie.emplace(settings, observerFile, 256, 256, nullptr, nullptr, report, meter, false);
                lane.stage = 0;
                const auto start = now();
                for (int stage = 1; stage <= 3; ++stage) {
                    while (requested < stage && !stop.stop_requested())
                        Sleep(1);
                    if (stop.stop_requested())
                        break;
                    const auto expected = observing ? (stage == 1   ? 0xff873eu
                                                       : stage == 2 ? 0x40b7f5u
                                                                    : 0xff2222u)
                                                    : (stage == 2 ? 0x1544bdu : 0x21ac65u);
                    for (int i = 0; i < 4; ++i) {
                        const bool onlyMain = stage == 3 && !observing;
                        require(covers(pair.root) && covers(pair.cover) &&
                                    (onlyMain || (covers(observer.root) && covers(observer.cover))) &&
                                    (stage == 3 && observing ? !IsWindowVisible(toolbar) : covers(toolbar)) &&
                                    ownsPatch(onlyMain ? toolbar : observer.cover),
                                "duplex fixture occluded or moved");
                        capture.read(result);
                        require(result.w == 8 && result.h == 8 &&
                                    std::all_of(result.pixels, result.pixels + 64,
                                                [expected](uint32_t px) { return (px & 0xffffff) == expected; }),
                                observing ? "observer missed main UI or included itself"
                                          : "tool leaked into main take");
                        if (movie) {
                            scaled.fit(result);
                            movie->write(start + Tick(lane.samples.size()) * second / settings.fps, scaled, {});
                        }
                        lane.samples.push_back(result.pixels[27] & 0xffffff);
                    }
                    lane.stage = stage;
                }
                if (movie)
                    movie->finish();
            } catch (const std::exception& e) {
                lane.error = string(observing ? "observer" : "main") + " at stage " +
                             std::to_string(requested.load()) + ": " + e.what();
            }
            if (SUCCEEDED(hr))
                RoUninitialize();
            lane.done = true;
        };
        auto wait = [&](auto ready) {
            const auto deadline = now() + second * 10;
            for (;;) {
                const bool complete = ready();
                for (auto lane : {&mainLane, &observerLane})
                    if (lane->done && !lane->error.empty())
                        throw std::runtime_error(lane->error);
                if (complete)
                    return;
                require(now() < deadline, "duplex capture timed out");
                MSG m{};
                while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
                    DispatchMessageW(&m);
                Sleep(1);
            }
        };
        std::jthread outer(run, true);
        wait([&] { return observerLane.stage == 0; });
        std::jthread inner(run, false);
        wait([&] { return mainLane.stage == 0; });
        for (int stage = 1; stage <= 3; ++stage) {
            if (stage == 3) {
                (observerStopsFirst ? outer : inner).request_stop();
                wait([&] { return (observerStopsFirst ? observerLane : mainLane).done.load(); });
            }
            paint(pair.root, stage == 2 ? RGB(21, 68, 189) : RGB(33, 172, 101));
            if (stage == 3 && !observerStopsFirst)
                ShowWindow(toolbar, SW_HIDE);
            else
                paint(toolbar, stage == 2 ? RGB(64, 183, 245) : RGB(255, 135, 62));
            if (stage == 3 && observerStopsFirst) {
                DestroyWindow(std::exchange(observer.cover, nullptr));
                DestroyWindow(std::exchange(observer.root, nullptr));
                awaitTile("observerClosed", toolbar, 0xff873e);
            } else {
                // Present a distinct uppermost swatch after repainting both underlying layers.
                paint(observer.cover, RGB(124, 48, 100 + stage));
                awaitTile("observer", observer.cover, 0x7c3064u + stage);
            }
            if (stage == 1) {
                // A standalone camera click reads on behalf of the UI thread.
                // Its transient sampler must not tear down either recording.
                RegionCapture camera(region, std::span<const HWND>(tools).subspan(3));
                Surface still;
                require(ownsPatch(observer.cover) && covers(toolbar), "camera fixture occluded");
                camera.read(still);
                require(still.w == 8 && still.h == 8 &&
                            std::all_of(still.pixels, still.pixels + 64,
                                        [](uint32_t v) { return (v & 0xffffff) == 0xff873e; }),
                        "camera could not see the main toolbar through its own controls");
                doc["camera"] = true;
            }
            requested = stage;
            wait([&] {
                return stage == 3 ? (mainLane.done && observerLane.done)
                                  : (mainLane.stage == stage && observerLane.stage == stage);
            });
        }
        outer.join();
        inner.join();
        doc["duplex"][observerStopsFirst ? "observerFirst" : "mainFirst"] = {{"main", mainLane.samples},
                                                                             {"observer", observerLane.samples}};
    }
    DestroyWindow(toolbar);
    paint(pair.root, RGB(33, 172, 101));
    awaitTile("unfiltered", pair.cover, 0xff2222);
    require(!green() && ((patch.pixels[27] >> 16) & 255) > 180, "layer missed by unfiltered capture");
    // Negative control. The previous release used global exclusion and the
    // upper swatch could still receive input while disappearing from a relay.
    ShowWindow(pair.cover, SW_HIDE);
    SetWindowLongPtrW(pair.cover, GWL_EXSTYLE, GetWindowLongPtrW(pair.cover, GWL_EXSTYLE) & ~WS_EX_LAYERED);
    require(SetWindowDisplayAffinity(pair.cover, WDA_EXCLUDEFROMCAPTURE), "no affinity");
    SetWindowLongPtrW(pair.cover, GWL_EXSTYLE, GetWindowLongPtrW(pair.cover, GWL_EXSTYLE) | WS_EX_LAYERED);
    require(UpdateLayeredWindow(pair.cover, nullptr, &at, &dim, red.dc, &zero, 0, &blend, ULW_ALPHA),
            "no protected layer");
    show(pair.cover);
    DwmFlush();
    DwmFlush();
    awaitTile("excluded", pair.cover, 0x21ac65);
    require(green(), "excluded overlay contaminated synthetic color");
    doc["excluded"] = true;
}
} // namespace cf

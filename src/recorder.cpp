#include "recorder.h"
#include <roapi.h>
#include "window_capture.h"
#include "region_capture.h"
#include "gate_tokens.h"
#include <mmsystem.h>
namespace cf {
json Report::describe() const {
    return {{"file", utf8(file.native())},
            {"warning", error},
            {"targetClosed", targetClosed},
            {"frames", frames},
            {"skipped", skipped},
            {"w", w},
            {"h", h},
            {"duration", duration / double(second)},
            {"heard", heard},
            {"fragmented", fragmented},
            {"peak", peak}};
}
Timeline::Timeline(Settings s, const fs::path& file, int w, int h, Sound* a, Sound* b, Report& r, Monitor& m,
                   bool hardware)
    : config(s), mic(a), system(b), mixer(s), movie(file, w, h, s, hardware), report(r), meter(m) {
    report.w = movie.w;
    report.h = movie.h;
    report.fragmented = movie.fragmented;
}
void Timeline::flush(Tick until) {
    while (!queue.empty() && queue.front().wall <= until) {
        auto [wall, from, to] = queue.front();
        queue.pop_front();
        auto count = size_t(to - from);
        vector<float> a(count), b(count);
        vector<int16_t> pcm(count);
        if (mic)
            mic->read(wall, a);
        if (system)
            system->read(wall, b);
        auto level = mixer.process(a, b, pcm);
        report.peak = max(report.peak, level.peak);
        // Silence is valid content. This signal belongs to live feedback, not file errors.
        if (!level.silent)
            report.heard = true;
        quiet = level.silent ? quiet + Tick(count) : 0;
        meter.level = mic ? level.speech : level.peak;
        meter.silent = mic && quiet > rate * 4;
        movie.audio(pcm, from);
    }
}
void ToolbarFrame::paint(Surface& dst, bool cursor) const {
    if (!strip.dc || width(selection) <= 0 || height(selection) <= 0)
        return;
    const double sx = double(dst.w) / width(selection), sy = double(dst.h) / height(selection);
    const int pad = min({int(std::round(gate::gap * dpi * min(sx, sy))), dst.w / 32, dst.h / 12});
    const double fit = min({sx, sy, double(dst.w - 2 * pad) / strip.w, double(dst.h - 2 * pad) / strip.h});
    auto scaled = [fit](int n) { return int(std::round(n * fit)); };
    const int w = max(1, scaled(strip.w)), h = max(1, scaled(strip.h));
    const int x = clamp(int(std::round((bounds.left - selection.left + strip.w * .5) * sx - w * .5)),
                        pad, dst.w - w - pad);
    const int y = clamp(int(std::round((bounds.top - selection.top + strip.h * .5) * sy - h * .5)),
                        pad, dst.h - h - pad);
    const int diameter = max(1, scaled(int(std::round(4 * gate::radius * dpi))));
    const auto save = SaveDC(dst.dc);
    auto clip = CreateRoundRectRgn(x, y, x + w, y + h, diameter, diameter);
    SelectClipRgn(dst.dc, clip);
    DeleteObject(clip);
    if (w == strip.w && h == strip.h)
        BitBlt(dst.dc, x, y, w, h, strip.dc, 0, 0, SRCCOPY);
    else {
        SetStretchBltMode(dst.dc, HALFTONE);
        SetBrushOrgEx(dst.dc, 0, 0, nullptr);
        StretchBlt(dst.dc, x, y, w, h, strip.dc, 0, 0, strip.w, strip.h, SRCCOPY);
    }
    RestoreDC(dst.dc, save);
    if (hint.dc) {
        const int tw = scaled(hint.w), th = scaled(hint.h), gap = max(1, scaled(int(gate::tipGap * dpi)));
        const int tx = clamp(x + scaled(hintBounds.left - bounds.left), 0, max(0, dst.w - tw));
        int ty = y - gap - th;
        if (ty < 0 || (hintBounds.top >= bounds.bottom && y + h + gap + th <= dst.h))
            ty = y + h + gap;
        if (tw && th && tw <= dst.w && ty + th <= dst.h)
            AlphaBlend(dst.dc, tx, ty, tw, th, hint.dc, 0, 0, hint.w, hint.h, {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
    }
    if (cursor && pointer.x >= 0 && pointer.y >= 0) {
        Ink over;
        over.dpi = float(dpi * fit);
        over.mouse = {x + scaled(pointer.x), y + scaled(pointer.y)};
        over.clicked = pressed;
        Gdiplus::Graphics g(dst.dc);
        over.paint(g, 0, true);
    }
    GdiFlush();
}
void Timeline::write(Tick at, const Surface& base, const Ink& ink, int skipped, const ToolbarFrame* toolbar) {
    auto pts = [this](Tick i) { return i * second / config.fps; };
    auto samples = [this](Tick i) { return i * rate / config.fps; };
    Tick index = nextFrame + skipped;
    if (mic || system) {
        for (Tick i = nextFrame; i <= index; ++i)
            queue.push_back({at - (pts(index) - pts(i)), samples(i), samples(i + 1)});
        flush(at - second / 8);
    }
    compose(composed, base, ink, at, config.cursor && (!toolbar || toolbar->pointer.x < 0));
    if (toolbar)
        toolbar->paint(composed, config.cursor);
    movie.frame(composed, pts(index), pts(index + 1) - pts(index));
    ++report.frames;
    report.skipped += skipped;
    nextFrame = index + 1;
    meter.elapsed = report.duration = pts(nextFrame);
}
void Timeline::suspend(bool paused) {
    if (mic)
        mic->suspend(paused);
    if (system)
        system->suspend(paused);
    if (paused) {
        flush(LLONG_MAX);
        meter.level = 0;
    }
}
void Timeline::finish() {
    if (!queue.empty()) {
        Tick remaining = queue.back().wall + second / 9 - now();
        if (remaining > 0 && remaining < second)
            Sleep(DWORD(remaining / 10000 + 1));
        try {
            flush(LLONG_MAX);
        } catch (const std::exception& e) {
            report.error = e.what();
        }
    }
    movie.close();
}
void Recorder::start(Scene& state, Settings s, fs::path output, OpenAudio openAudio) {
    if (worker.joinable())
        throw std::runtime_error("已有录制任务");
    if (!openAudio)
        openAudio = [](const string& id, bool system) -> std::unique_ptr<Sound> {
            return std::make_unique<AudioDevice>(id, system);
        };
    worker = std::jthread([this, &state, s, output, openAudio](std::stop_token stop) {
        auto hr = RoInitialize(RO_INIT_MULTITHREADED);
        timeBeginPeriod(1);
        auto part = output;
        part.replace_extension(L".part.mp4");
        try {
            check(hr, "无法启动录制线程");
            if (fs::space(output.parent_path()).available < 128 * 1024 * 1024)
                throw std::runtime_error("可用空间不足 128 MB，请清理磁盘后再试");
            RECT area;
            HWND hwnd;
            {
                std::lock_guard hold(state.lock);
                area = state.area;
                hwnd = state.window;
            }
            std::unique_ptr<WindowCapture> window;
            std::unique_ptr<RegionCapture> region;
            std::shared_ptr<Surface> savedStill;
            std::unique_ptr<Sound> mic, loop;
            if (s.mic)
                mic = openAudio(s.device, false);
            if (s.system)
                loop = openAudio("", true);
            Timeline timeline(s, part, width(area), height(area), mic.get(), loop.get(), report, meter);
            std::array<std::shared_ptr<Surface>, 3> pool;
            for (auto& p : pool)
                p = std::make_shared<Surface>();
            Tick wall = now(), next = wall, actual = 0;
            Tick epoch = wall, localFrame = 0;
            bool wasPaused = false;
            try {
                while (!stop.stop_requested()) {
                    Tick t = now();
                    if (t < next) {
                        Sleep(DWORD(clamp<Tick>((next - t) / 10000, 1, 6)));
                        continue;
                    }
                    std::shared_ptr<Surface> base;
                    std::shared_ptr<const ToolbarFrame> toolbar;
                    Ink ink;
                    bool pause;
                    {
                        std::lock_guard hold(state.lock);
                        area = state.area;
                        pause = state.paused;
                        base = state.still;
                        ink = state.ink;
                        toolbar = state.toolbar;
                    }
                    // A closed source ends an existing clip normally, including while
                    // minimized. Frozen narration can outlive its source window.
                    if (hwnd && !base && !IsWindow(hwnd)) {
                        if (!report.frames)
                            throw std::runtime_error("目标窗口已关闭，无法开始录制");
                        report.targetClosed = true;
                        break;
                    }
                    if (pause) {
                        if (!wasPaused) {
                            timeline.suspend(true);
                            if (window)
                                window->suspend();
                            wasPaused = true;
                        }
                        Sleep(8);
                        continue;
                    }
                    if (wasPaused)
                        timeline.suspend(false);
                    if (wasPaused || !meter.ready) {
                        next = epoch = t;
                        localFrame = 0;
                        wasPaused = false;
                    }
                    if (base) {
                        savedStill = base;
                        if (window)
                            window->suspend();
                    }
                    if (!base) {
                        auto it = std::find_if(pool.begin(), pool.end(), [](auto& p) { return p.use_count() == 1; });
                        if (it == pool.end()) {
                            Sleep(1);
                            continue;
                        }
                        auto fresh = *it;
                        if (hwnd) {
                            RECT bounds{};
                            if (!window || !window->active()) {
                                try {
                                    if (!windowBox(hwnd, bounds) || !MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL))
                                        throw std::runtime_error("请先还原目标窗口");
                                    if (window)
                                        window->resume(hwnd);
                                    else
                                        window = std::make_unique<WindowCapture>(hwnd);
                                } catch (...) {
                                    if (!savedStill)
                                        throw;
                                    {
                                        std::lock_guard guard(state.lock);
                                        state.latest = savedStill;
                                    }
                                    meter.windowLost = true;
                                    Sleep(8);
                                    continue;
                                }
                                wall = t;
                            }
                            if (!windowBox(hwnd, bounds) || !MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL)) {
                                std::lock_guard hold(state.lock);
                                state.paused = true;
                                continue;
                            }
                            bool gotFrame;
                            try {
                                gotFrame = window->next(*fresh);
                            } catch (const std::exception&) {
                                // The window may disappear between IsWindow and the WGC read.
                                if (!report.frames || IsWindow(hwnd))
                                    throw;
                                report.targetClosed = true;
                                break;
                            }
                            if (!gotFrame) {
                                {
                                    std::lock_guard hold(state.lock);
                                    base = state.latest;
                                }
                                if (!base) {
                                    if (t - wall > second * 3)
                                        throw std::runtime_error("窗口没有可用画面，请改为固定区域录制");
                                    Sleep(3);
                                    continue;
                                }
                            } else {
                                base = fresh;
                                savedStill.reset();
                            }
                        } else {
                            if (!region)
                                region = std::make_unique<RegionCapture>(area, state.controls);
                            region->read(*fresh);
                            base = fresh;
                        }
                        std::lock_guard hold(state.lock);
                        state.latest = base;
                    }
                    if (!base)
                        continue;
                    if (width(area) > 0 && height(area) > 0 && (width(area) != base->w || height(area) != base->h)) {
                        auto adjust = [&](POINT& p) {
                            p.x = MulDiv(p.x, base->w, width(area));
                            p.y = MulDiv(p.y, base->h, height(area));
                        };
                        if (ink.mouse.x >= 0)
                            adjust(ink.mouse);
                        for (auto& stroke : ink.strokes)
                            for (auto& p : stroke.points)
                                adjust(p);
                    }
                    // Schedule in rational frame units. Never let Sleep jitter create gaps
                    // in the microphone packets or accumulate a fractional-frame drift.
                    Tick scheduled = max(localFrame, (t - epoch) * s.fps / second);
                    int dropped = int(scheduled - localFrame);
                    if (dropped > s.fps * 4)
                        throw std::runtime_error("采集中断超过四秒，已停止以免音画错位");
                    timeline.write(epoch + scheduled * second / s.fps, *base, ink, dropped, toolbar.get());
                    meter.ready = true;
                    localFrame = scheduled + 1;
                    next = epoch + localFrame * second / s.fps;
                    if (t - actual > second * 2) {
                        actual = t;
                        if (fs::space(output.parent_path()).available < 64 * 1024 * 1024)
                            throw std::runtime_error("磁盘空间不足，录制提前结束");
                    }
                }
            } catch (const std::exception& e) {
                report.error = e.what();
            }
            timeline.finish();
            if (report.frames) {
                fs::rename(part, output);
                report.file = output;
            } else {
                std::error_code ec;
                fs::remove(part, ec);
                if (report.error.empty())
                    report.error = "录制未开始";
            }
        } catch (const std::exception& e) {
            if (report.error.empty())
                report.error = e.what();
        }
        timeEndPeriod(1);
        if (SUCCEEDED(hr))
            RoUninitialize();
        meter.finished = true;
    });
}
void Recorder::stop() {
    worker.request_stop();
}
void Recorder::join() {
    if (worker.joinable())
        worker.join();
}
Recorder::~Recorder() {
    stop();
    join();
}
} // namespace cf

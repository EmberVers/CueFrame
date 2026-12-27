#include "recorder.h"
#include "storage.h"
#include <roapi.h>
#include "window_capture.h"
#include "region_capture.h"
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
void Timeline::write(Tick at, const Surface& base, const Ink& ink, int skipped, const ToolbarFrame* toolbar) {
    auto pts = [this](Tick i) { return i * second / config.fps; };
    auto samples = [this](Tick i) { return i * rate / config.fps; };
    Tick index = nextFrame + skipped;
    if (mic || system) {
        for (Tick i = nextFrame; i <= index; ++i)
            queue.push_back({at - (pts(index) - pts(i)), samples(i), samples(i + 1)});
        flush(at - second / 8);
    }
    renderRecordingFrame(composed, base, ink, at, config.cursor, toolbar);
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
void Timeline::finish(std::stop_source stopAudio) {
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
    // Allow the final WASAPI packet to arrive, then close the microphone
    // before potentially slow encoder finalization.
    stopAudio.request_stop();
    movie.close();
}
void Recorder::start(std::shared_ptr<Scene> scene, Settings s, fs::path output, OpenAudio openAudio) {
    if (worker.joinable())
        throw std::runtime_error("已有录制任务");
    worker = std::jthread([job = take, scene, s, output, openAudio](std::stop_token stop) {
        auto& state = *scene;
        auto& report = job->report;
        auto& meter = job->meter;
        auto hr = RoInitialize(RO_INIT_MULTITHREADED);
        timeBeginPeriod(1);
        auto part = output;
        part.replace_extension(L".part.mp4");
        bool opened = false;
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
            // Hardware MFT activation can block inside D3D device creation before
            // even the first frame. Use the Windows software H.264 path for live
            // takes. Do not acquire any audio endpoint until the writer is ready.
            Timeline timeline(s, part, width(area), height(area), nullptr, nullptr, report, meter, false);
            opened = true;
            auto input = [&](const string& id, bool system) -> std::unique_ptr<Sound> {
                if (stop.stop_requested())
                    return {};
                if (openAudio)
                    return openAudio(id, system);
                return std::make_unique<AudioDevice>(id, system, job->audioStop.get_token());
            };
            if (s.mic)
                mic = input(s.device, false);
            if (s.system)
                loop = input("", true);
            timeline.attachAudio(mic.get(), loop.get());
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
                        ink = state.ink.snapshot();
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
                                    // The target can close during resume, just as it can during a frame read.
                                    if (report.frames && !IsWindow(hwnd)) {
                                        report.targetClosed = true;
                                        break;
                                    }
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
                    if (stop.stop_requested())
                        break;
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
            timeline.finish(job->audioStop);
            if (report.frames) {
                fs::rename(part, output);
                report.file = output;
            } else if (report.error.empty())
                report.error = "录制未开始";
        } catch (const std::exception& e) {
            if (report.error.empty())
                report.error = e.what();
        }
        if (opened && !report.frames) {
            std::error_code ec;
            fs::remove(part, ec);
        }
        timeEndPeriod(1);
        if (SUCCEEDED(hr))
            RoUninitialize();
        // Exactly one side takes ownership of the result. A late completion
        // must not reach a new overlay, a panel ticket or the clipboard.
        const bool retired = job->claimed.exchange(true);
        if (retired && !report.file.empty()) {
            try {
                if (isDraft(report.file))
                    report.file = keep(report.file, false);
            } catch (...) {
                // Leave the file in Drafts if the library is unavailable.
            }
        }
        if (retired)
            --pending;
        meter.finished = true;
    });
}
void Recorder::stop() {
    worker.request_stop();
    if (!meter.ready)
        take->audioStop.request_stop();
}
bool Recorder::retire() {
    stop();
    take->audioStop.request_stop();
    if (!worker.joinable())
        return false;
    ++pending;
    if (take->claimed.exchange(true)) {
        --pending;
        return false;
    }
    worker.detach();
    return true;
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

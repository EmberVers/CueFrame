#pragma once
#include "audio.h"
#include "media.h"
#include "recording_frame.h"
namespace cf {
struct Scene {
    std::mutex lock;
    Ink ink;
    HWND window = nullptr;
    // Fixed-region capture filters only these recorder-owned windows.
    std::array<HWND, 7> controls{}; // Main and observer triplets, then the main brush popover.
    RECT area{};
    std::shared_ptr<Surface> still, latest;
    std::shared_ptr<const ToolbarFrame> toolbar;
    std::atomic<bool> paused = false;
};
struct Report {
    fs::path file;
    string error;
    int frames = 0, skipped = 0, w = 0, h = 0;
    Tick duration = 0;
    bool fragmented = false, heard = false, targetClosed = false;
    float peak = 0;
    json describe() const;
};
struct Monitor {
    std::atomic<float> level = 0;
    std::atomic<bool> silent = false, ready = false, finished = false, windowLost = false;
    std::atomic<Tick> elapsed = 0;
};
// One output clock for picture and sound. Each tick maps to an absolute QPC
// interval so that skipped frames cannot shift the narration relative to the ink.
class Timeline {
    Settings config;
    Sound *mic, *system;
    Mixer mixer;
    Movie movie;
    Surface composed;
    Report& report;
    Monitor& meter;
    struct Span {
        Tick wall;
        Tick from, to;
    };
    std::deque<Span> queue;
    Tick nextFrame = 0, quiet = 0;
    void flush(Tick until);

  public:
    Timeline(Settings s, const fs::path& file, int w, int h, Sound* a, Sound* b, Report& r, Monitor& m,
             bool hardware = true);
    void attachAudio(Sound* input, Sound* playback) { mic = input; system = playback; }
    void write(Tick at, const Surface& base, const Ink& ink, int skipped = 0, const ToolbarFrame* toolbar = nullptr);
    void suspend(bool paused);
    void finish(std::stop_source stopAudio = std::stop_source(std::nostopstate));
};
class Recorder {
    // The encoder can remain in a driver call after the overlay has closed.
    // Its worker owns only this take, never the UI or the next recording.
    struct Take {
        Monitor meter;
        Report report;
        std::stop_source audioStop;
        std::atomic<bool> claimed = false;
    };
    std::shared_ptr<Take> take = std::make_shared<Take>();
    static inline std::atomic<unsigned> pending = 0;
    std::jthread worker;

  public:
    Monitor& meter = take->meter;
    Report& report = take->report;
    using OpenAudio = std::unique_ptr<Sound> (*)(const string& device, bool system);
    void start(std::shared_ptr<Scene> scene, Settings s, fs::path output, OpenAudio openAudio = nullptr);
    void stop();
    bool retire();
    static bool finishingInBackground() { return pending.load() != 0; }
    void join();
    ~Recorder();
};
} // namespace cf

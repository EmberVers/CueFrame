#pragma once
#include "audio.h"
#include "media.h"
namespace cf {
// Immutable copies of the rendered controls. Never expand a desktop read to
// include the strip, even if the user drags it onto another monitor.
struct ToolbarFrame {
    Surface strip, hint;
    RECT selection{}, bounds{}, hintBounds{};
    POINT pointer{-1, -1};
    float dpi = 1;
    bool pressed = false;
    void paint(Surface& dst, bool cursor) const;
};
struct Scene {
    std::mutex lock;
    Ink ink;
    HWND window = nullptr;
    // Fixed-region capture filters only these recorder-owned windows.
    std::array<HWND, 6> controls{};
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
    void write(Tick at, const Surface& base, const Ink& ink, int skipped = 0, const ToolbarFrame* toolbar = nullptr);
    void suspend(bool paused);
    void finish();
};
class Recorder {
    std::jthread worker;

  public:
    Monitor meter;
    Report report;
    using OpenAudio = std::unique_ptr<Sound> (*)(const string& device, bool system);
    void start(Scene& state, Settings s, fs::path output, OpenAudio openAudio = nullptr);
    void stop();
    void join();
    ~Recorder();
};
} // namespace cf

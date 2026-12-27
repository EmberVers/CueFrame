#pragma once
#include "common.h"
namespace cf {
json devices();
// Voice and loopback have separate clocks, all readings use QPC ticks.
struct Levels {
    float input = 0, peak = 0, speech = 0;
    bool silent = true;
};
class Mixer {
    Settings cfg;
    float prevX = 0, prevY = 0, envelope = 0, compressor = 1, floorGain = 1, autoGain = 1;

  public:
    explicit Mixer(Settings s) : cfg(std::move(s)) {}
    Levels process(std::span<const float> mic, std::span<const float> loop, std::span<int16_t> output);
};
struct Sound {
    virtual ~Sound() = default;
    virtual void suspend(bool) {}
    virtual void read(Tick at, std::span<float> out) = 0;
};
class AudioDevice final : public Sound {
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    AudioDevice(const string& id, bool system, std::stop_token cancelled = {});
    void read(Tick at, std::span<float> out) override;
    void suspend(bool paused) override;
    ~AudioDevice();
};
class Audition {
    std::jthread worker;
    std::atomic<Tick> finishAt{0};
    vector<float> buffer;
    json render(Settings s);

  public:
    ~Audition();
    void start(Settings s, std::function<void(json)> post, std::unique_ptr<Sound> fixture = {});
    void finish();
    void adjust(Settings s, std::function<void(json)> post);
    void stop();
};
} // namespace cf

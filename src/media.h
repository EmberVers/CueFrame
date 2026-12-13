#pragma once
#include "surface.h"
namespace cf {
struct Movie {
    struct Impl;
    std::unique_ptr<Impl> impl;
    int w = 0, h = 0;
    bool hardwareAllowed = false, fragmented = false;
    Movie(const fs::path& file, int width, int height, const Settings& config, bool allowHardware = true);
    ~Movie();
    void frame(const Surface& pixels, Tick pts, Tick duration);
    void audio(std::span<const int16_t> pcm, Tick firstSample);
    void close();
};
} // namespace cf

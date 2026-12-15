#pragma once
#include "surface.h"
namespace cf {
// Filter only this recording's UI, never another desktop viewer's feed.
// Independent callers share one thread for the native sampler callbacks.
class RegionCapture {
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    RegionCapture(RECT area, std::span<const HWND> controls);
    ~RegionCapture();
    void read(Surface& target);
};
} // namespace cf

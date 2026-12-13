#pragma once
#include "surface.h"
namespace cf {
// Filter only this recording's UI, never another desktop viewer's feed.
// Construct and read on the same capture worker. No visible magnifier.
class RegionCapture {
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    RegionCapture(RECT area, std::span<const HWND> controls);
    ~RegionCapture();
    void read(Surface& target);
};
} // namespace cf

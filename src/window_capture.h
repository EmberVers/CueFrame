#pragma once
#include "surface.h"
namespace cf {
bool windowBox(HWND window, RECT& r);
class WindowCapture {
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    explicit WindowCapture(HWND window);
    ~WindowCapture();
    bool next(Surface& frame);
    void suspend();
    void resume(HWND hwnd);
    bool active() const;
};
} // namespace cf

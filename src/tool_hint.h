#pragma once
#include "surface.h"

namespace cf {
// Native strips have no WebView space above or below the hovered control.
// Keep one non-activating window per strip, also known to the capture filter.
class ToolHint {
    HWND window = nullptr, owner = nullptr;
    friend struct Harness;
    Surface image;

  public:
    ToolHint() = default;
    ~ToolHint() { reset(); }
    ToolHint(const ToolHint&) = delete;
    ToolHint& operator=(const ToolHint&) = delete;
    HWND handle() const { return window; }
    const Surface& bitmap() const { return image; }
    void attach(HWND parent);
    void show(wstring label, RECT strip, int center);
    void hide();
    void reset();
};
} // namespace cf

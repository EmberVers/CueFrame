#pragma once
#include "common.h"
#include "surface.h"
namespace cf {
// Immutable copies of the rendered controls. Never expand a desktop read to
// include the strip, even if the user drags it onto another monitor.
struct ToolbarFrame {
    Surface strip, hint, popup;
    RECT selection{}, bounds{}, hintBounds{}, popupBounds{};
    POINT pointer{-1, -1};
    float dpi = 1;
    bool pressed = false, overPopup = false;
    void paint(Surface& dst, bool cursor) const;
};
void renderRecordingFrame(Surface& dst, const Surface& base, const Ink& ink, Tick at, bool cursor,
                          const ToolbarFrame* toolbar);
} // namespace cf

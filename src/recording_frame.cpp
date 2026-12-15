#include "recording_frame.h"
#include "gate_tokens.h"
namespace cf {
void ToolbarFrame::paint(Surface& dst, bool cursor) const {
    if (!strip.dc || width(selection) <= 0 || height(selection) <= 0)
        return;
    const double sx = double(dst.w) / width(selection), sy = double(dst.h) / height(selection);
    const int pad = min({int(std::round(gate::gap * dpi * min(sx, sy))), dst.w / 32, dst.h / 12});
    const double fit = min({sx, sy, double(dst.w - 2 * pad) / strip.w, double(dst.h - 2 * pad) / strip.h});
    auto scaled = [fit](int n) { return int(std::round(n * fit)); };
    const int w = max(1, scaled(strip.w)), h = max(1, scaled(strip.h));
    const int x = clamp(int(std::round((bounds.left - selection.left + strip.w * .5) * sx - w * .5)),
                        pad, dst.w - w - pad);
    const int y = clamp(int(std::round((bounds.top - selection.top + strip.h * .5) * sy - h * .5)),
                        pad, dst.h - h - pad);
    const int diameter = max(1, scaled(int(std::round(4 * gate::radius * dpi))));
    const auto save = SaveDC(dst.dc);
    auto clip = CreateRoundRectRgn(x, y, x + w, y + h, diameter, diameter);
    SelectClipRgn(dst.dc, clip);
    DeleteObject(clip);
    if (w == strip.w && h == strip.h)
        BitBlt(dst.dc, x, y, w, h, strip.dc, 0, 0, SRCCOPY);
    else {
        SetStretchBltMode(dst.dc, HALFTONE);
        SetBrushOrgEx(dst.dc, 0, 0, nullptr);
        StretchBlt(dst.dc, x, y, w, h, strip.dc, 0, 0, strip.w, strip.h, SRCCOPY);
    }
    RestoreDC(dst.dc, save);
    if (hint.dc) {
        const int tw = scaled(hint.w), th = scaled(hint.h), gap = max(1, scaled(int(gate::tipGap * dpi)));
        const int tx = clamp(x + scaled(hintBounds.left - bounds.left), 0, max(0, dst.w - tw));
        int ty = y - gap - th;
        if (ty < 0 || (hintBounds.top >= bounds.bottom && y + h + gap + th <= dst.h))
            ty = y + h + gap;
        if (tw && th && tw <= dst.w && ty + th <= dst.h)
            AlphaBlend(dst.dc, tx, ty, tw, th, hint.dc, 0, 0, hint.w, hint.h, {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
    }
    if (cursor && pointer.x >= 0 && pointer.y >= 0) {
        Ink over;
        over.dpi = float(dpi * fit);
        over.mouse = {x + scaled(pointer.x), y + scaled(pointer.y)};
        over.clicked = pressed;
        Gdiplus::Graphics g(dst.dc);
        over.paint(g, 0, true);
    }
    GdiFlush();
}
void renderRecordingFrame(Surface& dst, const Surface& base, const Ink& ink, Tick at, bool cursor,
                          const ToolbarFrame* toolbar) {
    compose(dst, base, ink, at, cursor && (!toolbar || toolbar->pointer.x < 0));
    if (toolbar)
        toolbar->paint(dst, cursor);
}
} // namespace cf

#include "recording_frame.h"
#include "gate_tokens.h"
namespace cf {
void ToolbarFrame::paint(Surface& dst, bool cursor) const {
    if (!strip.dc || width(selection) <= 0 || height(selection) <= 0)
        return;
    const double sx = double(dst.w) / width(selection), sy = double(dst.h) / height(selection);
    const int pad = min({int(std::round(gate::gap * dpi * min(sx, sy))), dst.w / 32, dst.h / 12});
    const int groupHeight = strip.h + (popup.dc ? popup.h + int(6 * dpi) : 0);
    const double fit = min({sx, sy, double(dst.w - 2 * pad) / strip.w, double(dst.h - 2 * pad) / groupHeight});
    auto scaled = [fit](int n) { return int(std::round(n * fit)); };
    const int w = max(1, scaled(strip.w)), h = max(1, scaled(strip.h));
    const int x = clamp(int(std::round((bounds.left - selection.left + strip.w * .5) * sx - w * .5)),
                        pad, dst.w - w - pad);
    int y = clamp(int(std::round((bounds.top - selection.top + strip.h * .5) * sy - h * .5)),
                        pad, dst.h - h - pad);
    const int diameter = max(1, scaled(int(std::round(4 * gate::radius * dpi))));
    const int pw = scaled(popup.w), ph = scaled(popup.h);
    const int gap = max(1, scaled(int(6 * dpi)));
    int px = 0, py = 0;
    if (popup.dc) {
        px = clamp(x + scaled(popupBounds.left - bounds.left), 0, max(0, dst.w - pw));
        // A strip outside the selection can be pinned to either edge in the MP4.
        bool below = popupBounds.top >= bounds.bottom;
        if (y + h + gap + ph > dst.h)
            below = false;
        if (y < gap + ph)
            below = true;
        if (below)
            y = min(y, max(0, dst.h - ph - gap - h));
        py = below ? y + h + gap : y - gap - ph;
    }
    auto paintControl = [&](const Surface& image, int left, int top, int cw, int ch) {
        const auto save = SaveDC(dst.dc);
        auto clip = CreateRoundRectRgn(left, top, left + cw, top + ch, diameter, diameter);
        SelectClipRgn(dst.dc, clip);
        DeleteObject(clip);
        if (cw == image.w && ch == image.h)
            BitBlt(dst.dc, left, top, cw, ch, image.dc, 0, 0, SRCCOPY);
        else {
            SetStretchBltMode(dst.dc, HALFTONE);
            SetBrushOrgEx(dst.dc, 0, 0, nullptr);
            StretchBlt(dst.dc, left, top, cw, ch, image.dc, 0, 0, image.w, image.h, SRCCOPY);
        }
        RestoreDC(dst.dc, save);
    };
    paintControl(strip, x, y, w, h);
    if (popup.dc)
        paintControl(popup, px, py, pw, ph);
    if (hint.dc) {
        const int tw = scaled(hint.w), th = scaled(hint.h);
        const int tx = clamp(x + scaled(hintBounds.left - bounds.left), 0, max(0, dst.w - tw));
        int ty = (popup.dc ? min(y, py) : y) - gap - th;
        const int bottom = (popup.dc ? max(y + h, py + ph) : y + h) + gap;
        if (ty < 0 || (hintBounds.top >= bounds.bottom && bottom + th <= dst.h))
            ty = bottom;
        if (tw && th && tw <= dst.w && ty + th <= dst.h)
            AlphaBlend(dst.dc, tx, ty, tw, th, hint.dc, 0, 0, hint.w, hint.h, {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
    }
    if (cursor && (overPopup || (pointer.x >= 0 && pointer.y >= 0))) {
        Ink over;
        over.dpi = float(dpi * fit);
        over.mouse = {(overPopup ? px : x) + scaled(pointer.x), (overPopup ? py : y) + scaled(pointer.y)};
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

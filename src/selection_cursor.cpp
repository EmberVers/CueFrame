#include "overlay.h"

namespace cf {
namespace gd = Gdiplus;

void Toolbar::handPath(gd::GraphicsPath& path, bool closed) {
    if (closed) {
        path.AddBezier(8, 14, 7, 9, 9, 8, 12, 10);
        path.AddBezier(12, 10, 12, 7, 16, 7, 17, 9);
        path.AddBezier(17, 9, 19, 7, 22, 8, 22, 11);
        path.AddBezier(22, 11, 26, 9, 26, 14, 25, 18);
        path.AddBezier(25, 18, 25, 21, 22, 22, 22, 25);
    } else {
        path.AddLine(8, 16, 5, 8);
        path.AddBezier(5, 8, 4, 5, 8, 4, 9, 7);
        path.AddLine(9, 7, 12, 13);
        path.AddLine(12, 13, 11, 5);
        path.AddBezier(11, 5, 11, 2, 15, 2, 15, 5);
        path.AddLine(15, 5, 16, 12);
        path.AddLine(16, 12, 17, 5);
        path.AddBezier(17, 5, 18, 2, 21, 3, 21, 6);
        path.AddLine(21, 6, 20, 13);
        path.AddLine(20, 13, 23, 8);
        path.AddBezier(23, 8, 25, 5, 28, 7, 27, 10);
        path.AddBezier(27, 10, 24, 17, 25, 20, 22, 24);
        path.AddLine(22, 24, 22, 25);
    }
    path.AddLine(22, 25, 22, 27);
    path.AddLine(22, 27, 12, 27);
    path.AddBezier(12, 27, 12, 23, 7, 22, 4, 17);
    path.AddBezier(4, 17, 2, 14, 5, 12, 8, 16);
    path.CloseFigure();
}

// Both hand silhouettes use the same palm hotspot. IDC_HAND is the pointing
// finger used for buttons, so reserve it for the fallback.
HCURSOR Overlay::gripCursor(bool closed) {
    auto& hand = hands[closed];
    if (hand)
        return hand;
    const int size = max(24, GetSystemMetricsForDpi(SM_CXCURSOR, GetDpiForWindow(rootWnd)));
    Surface image(size, size);
    {
        gd::Bitmap bmp(size, size, size * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(image.pixels));
        gd::Graphics g(&bmp);
        g.Clear(0);
        g.ScaleTransform(size / 32.f, size / 32.f);
        g.SetSmoothingMode(gd::SmoothingModeAntiAlias);
        gd::GraphicsPath path;
        Toolbar::handPath(path, closed);
        gd::SolidBrush white(gd::Color(0xffffffff));
        gd::Pen outline(gd::Color(0xff15171a), 1.6f);
        outline.SetLineJoin(gd::LineJoinRound);
        g.FillPath(&white, &path);
        g.DrawPath(&outline, &path);
        if (closed)
            for (int x : {12, 17, 22})
                g.DrawLine(&outline, x, x == 22 ? 11 : 10, x, 14);
    }
    SelectObject(image.dc, image.old);
    image.old = nullptr;
    if (auto mask = CreateBitmap(size, size, 1, 1, nullptr)) {
        ICONINFO icon{FALSE, DWORD(size / 2), DWORD(size / 2), mask, image.bitmap};
        hand = CreateIconIndirect(&icon);
        DeleteObject(mask);
    }
    return hand ? hand : LoadCursorW(nullptr, IDC_HAND);
}

HCURSOR Overlay::canvasCursor(POINT p) {
    if (view == View::selection)
        return LoadCursorW(nullptr, IDC_CROSS);
    if (ready() && scene.ink.active == Tool::pointer &&
        (edge == moveArea || completingTap || (tap && !tap->due)))
        return gripCursor(true);
    switch (adjusting ? edge : handleAt(p)) {
    case 1:
    case 2:
        return LoadCursorW(nullptr, IDC_SIZEWE);
    case 4:
    case 8:
        return LoadCursorW(nullptr, IDC_SIZENS);
    case 5:
    case 10:
        return LoadCursorW(nullptr, IDC_SIZENWSE);
    case 6:
    case 9:
        return LoadCursorW(nullptr, IDC_SIZENESW);
    default:
        if (scene.ink.active != Tool::pointer)
            return LoadCursorW(nullptr, IDC_CROSS);
        return ready() ? gripCursor(false) : LoadCursorW(nullptr, IDC_ARROW);
    }
}
} // namespace cf

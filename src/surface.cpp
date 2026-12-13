#include "surface.h"
namespace cf {
namespace gd = Gdiplus;
void Surface::release() {
    if (dc && old)
        SelectObject(dc, old);
    if (bitmap)
        DeleteObject(bitmap);
    if (dc)
        DeleteDC(dc);
    w = h = 0;
    pixels = nullptr;
    dc = nullptr;
    bitmap = nullptr;
    old = nullptr;
}
void Surface::resize(int x, int y) {
    if (pixels && x == w && y == h)
        return;
    if (x < 1 || y < 1 || int64_t(x) * y > 120000000)
        throw std::runtime_error("画面尺寸超出支持范围，请缩小选区");
    release();
    BITMAPINFO bi{};
    auto& h1 = bi.bmiHeader;
    h1.biSize = sizeof(h1);
    h1.biWidth = x;
    h1.biHeight = -y;
    h1.biPlanes = 1;
    h1.biBitCount = 32;
    dc = CreateCompatibleDC(nullptr);
    bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
    if (!bitmap || !dc) {
        release();
        throw std::runtime_error("画布分配失败，请缩小选区");
    }
    old = SelectObject(dc, bitmap);
    w = x;
    h = y;
}
void Surface::copy(const Surface& other) {
    resize(other.w, other.h);
    GdiFlush();
    memcpy(pixels, other.pixels, size_t(w) * h * 4);
}
void Surface::crop(const Surface& other, RECT r) {
    resize(width(r), height(r));
    if (!BitBlt(dc, 0, 0, w, h, other.dc, r.left, r.top, SRCCOPY))
        throw std::runtime_error("无法裁剪画面");
    GdiFlush();
}
void Surface::fit(const Surface& src) {
    if (w == src.w && h == src.h) {
        copy(src);
        return;
    }
    double scale = min(double(w) / src.w, double(h) / src.h);
    int x = max(1, int(std::round(src.w * scale))), y = max(1, int(std::round(src.h * scale)));
    if (x != w || y != h)
        PatBlt(dc, 0, 0, w, h, BLACKNESS);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    if (!StretchBlt(dc, (w - x) / 2, (h - y) / 2, x, y, src.dc, 0, 0, src.w, src.h, SRCCOPY))
        throw std::runtime_error("画面缩放失败");
    GdiFlush();
}
void Surface::grab(RECT r) {
    resize(width(r), height(r));
    HDC screen = GetDC(nullptr);
    BOOL ok = screen && BitBlt(dc, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT);
    if (screen)
        ReleaseDC(nullptr, screen);
    if (!ok)
        throw std::runtime_error("无法读取选区，请确认屏幕可用");
    GdiFlush();
}
void Surface::png(const fs::path& p) const {
    GdiFlush();
    gd::Bitmap bmp(w, h, w * 4, PixelFormat32bppRGB, reinterpret_cast<BYTE*>(pixels));
    static const CLSID encoder{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
    if (bmp.Save(p.c_str(), &encoder) != gd::Ok)
        throw std::runtime_error("无法保存截图");
}
bool Surface::clipboard(HWND hwnd) const {
    auto copy = static_cast<HBITMAP>(CopyImage(bitmap, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));
    if (!copy)
        return false;
    if (!OpenClipboard(hwnd)) {
        DeleteObject(copy);
        return false;
    }
    EmptyClipboard();
    bool ok = SetClipboardData(CF_BITMAP, copy) != nullptr;
    CloseClipboard();
    if (!ok)
        DeleteObject(copy);
    return ok;
}
void rounded(gd::Graphics& g, gd::Brush& brush, float x, float y, float w, float h, float r) {
    gd::GraphicsPath p;
    float d = std::min({w, h, r * 2});
    if (d <= 0)
        return;
    p.AddArc(x, y, d, d, 180, 90);
    p.AddArc(x + w - d, y, d, d, 270, 90);
    p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    p.AddArc(x, y + h - d, d, d, 90, 90);
    p.CloseFigure();
    g.FillPath(&brush, &p);
}
void label(gd::Graphics& g, std::wstring_view text, int x, int y, int w, int h, float size, uint32_t color, bool bold,
           bool center, const wchar_t* font) {
    gd::Font f(font, size, bold ? gd::FontStyleBold : gd::FontStyleRegular, gd::UnitPixel);
    textRun(g, text, x, y, w, h, color, center, f);
}
void textRun(gd::Graphics& g, std::wstring_view text, int x, int y, int w, int h, uint32_t color, bool center,
             const gd::Font& f) {
    gd::StringFormat fmt;
    fmt.SetAlignment(center ? gd::StringAlignmentCenter : gd::StringAlignmentNear);
    fmt.SetLineAlignment(gd::StringAlignmentCenter);
    fmt.SetFormatFlags(gd::StringFormatFlagsNoWrap);
    fmt.SetTrimming(gd::StringTrimmingEllipsisCharacter);
    gd::SolidBrush b{gd::Color(color)};
    g.DrawString(text.data(), int(text.size()), &f, gd::RectF(float(x), float(y), float(w), float(h)), &fmt, &b);
}
void Ink::begin(POINT p, uint32_t color) {
    if (active == Tool::pointer || active == Tool::lens)
        return;
    if (strokes.size() >= 500)
        strokes.erase(strokes.begin());
    strokes.push_back({active, color, (active == Tool::marker ? 18.f : 4.f) * dpi, {p}});
    pressing = true;
    mouse = p;
}
void Ink::move(POINT p) {
    mouse = p;
    if (!pressing || strokes.empty())
        return;
    auto& s = strokes.back();
    auto& v = s.points;
    if (v.size() > 1 && (s.tool == Tool::arrow || s.tool == Tool::box)) {
        v.back() = p;
        return;
    }
    if (!v.empty() && (v.back().x != p.x || v.back().y != p.y) && v.size() < 20000)
        v.push_back(p);
}
void Ink::end(Tick t) {
    if (pressing && !strokes.empty())
        strokes.back().ended = t;
    pressing = false;
}
void Ink::prune(Tick t) {
    std::erase_if(strokes,
                  [t](const Stroke& s) { return s.tool == Tool::laser && s.ended && t - s.ended > 3 * second; });
}
void Ink::paint(gd::Graphics& g, Tick t, bool pointer, bool overlay) const {
    g.SetSmoothingMode(gd::SmoothingModeAntiAlias);
    for (auto& s : strokes) {
        if (s.points.empty())
            continue;
        float opacity = s.tool == Tool::marker ? .4f : 1.f;
        if (s.tool == Tool::laser && s.ended)
            opacity *= clamp(3.f - float(t - s.ended) / second, 0.f, 1.f);
        if (opacity <= 0)
            continue;
        gd::Color col((uint32_t(255 * opacity) << 24) | (s.color & 0xffffff));
        gd::Pen pen(col, s.size);
        pen.SetLineJoin(gd::LineJoinRound);
        pen.SetStartCap(gd::LineCapRound);
        pen.SetEndCap(gd::LineCapRound);
        vector<gd::Point> pts;
        pts.reserve(s.points.size());
        for (auto p : s.points)
            pts.emplace_back(p.x, p.y);
        auto a = pts.front(), b = pts.back();
        if (pts.size() == 1) {
            gd::SolidBrush dot(col);
            g.FillEllipse(&dot, a.X - s.size / 2, a.Y - s.size / 2, s.size, s.size);
        } else if (s.tool == Tool::box)
            g.DrawRectangle(&pen, min(a.X, b.X), min(a.Y, b.Y), abs(a.X - b.X), abs(a.Y - b.Y));
        else if (s.tool == Tool::arrow) {
            float angle = atan2f(float(b.Y - a.Y), float(b.X - a.X));
            float n = s.size * 4.2f;
            g.DrawLine(&pen, a, b);
            for (float da : {-.55f, .55f})
                g.DrawLine(&pen, float(b.X), float(b.Y), b.X - n * cosf(angle + da), b.Y - n * sinf(angle + da));
        } else
            g.DrawLines(&pen, pts.data(), int(pts.size()));
    }
    if (!pointer || mouse.x < 0 || mouse.y < 0 || active == Tool::lens)
        return;
    float x = float(mouse.x), y = float(mouse.y), s = dpi;
    float r = (clicked ? 18 : 12) * s;
    gd::SolidBrush tint(gd::Color(clicked ? 0x99ff683c : 0x44ffc15e));
    gd::Pen outline(gd::Color(0xeaffb650), 1.6f * s);
    g.FillEllipse(&tint, x - r, y - r, r * 2, r * 2);
    g.DrawEllipse(&outline, x - r, y - r, r * 2, r * 2);
    if (active == Tool::pointer && !overlay) {
        gd::PointF pts[] = {{x, y},
                            {x + 1 * s, y + 19 * s},
                            {x + 5.7f * s, y + 15 * s},
                            {x + 9 * s, y + 22 * s},
                            {x + 13 * s, y + 20 * s},
                            {x + 9.5f * s, y + 13.5f * s},
                            {x + 16 * s, y + 13 * s}};
        gd::SolidBrush fill(gd::Color(0xffffffff));
        gd::Pen edge(gd::Color(0xff111016), 1.5f * s);
        g.FillPolygon(&fill, pts, 7);
        g.DrawPolygon(&edge, pts, 7);
    }
}
void Ink::loupe(HDC dc, const Surface& src, int w, int h) const {
    if (active != Tool::lens || mouse.x < 0 || mouse.y < 0 || mouse.x >= w || mouse.y >= h)
        return;
    int r = min(int(94 * dpi), min(w, h) / 2);
    if (r < 10)
        return;
    int x = clamp(int(mouse.x), r, w - r), y = clamp(int(mouse.y), r, h - r);
    int sw = max(4, r * src.w / w), sh = max(4, r * src.h / h);
    int sx = clamp(int(mouse.x) * src.w / w - sw / 2, 0, max(0, src.w - sw)),
        sy = clamp(int(mouse.y) * src.h / h - sh / 2, 0, max(0, src.h - sh));
    auto clip = CreateEllipticRgn(x - r, y - r, x + r, y + r);
    auto save = SaveDC(dc);
    SelectClipRgn(dc, clip);
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchBlt(dc, x - r, y - r, 2 * r, 2 * r, src.dc, sx, sy, sw, sh, SRCCOPY);
    RestoreDC(dc, save);
    DeleteObject(clip);
    gd::Graphics g(dc);
    g.SetSmoothingMode(gd::SmoothingModeAntiAlias);
    gd::Pen edge(gd::Color(0xfff5bf62), 3.f * dpi);
    g.DrawEllipse(&edge, x - r, y - r, 2 * r, 2 * r);
    gd::Pen tip(gd::Color(0xfaff6744), 3.f * dpi);
    g.DrawEllipse(&tip, x - 5, y - 5, 10, 10);
}
void compose(Surface& dst, const Surface& frame, const Ink& ink, Tick at, bool cursor) {
    dst.copy(frame);
    {
        gd::Graphics g(dst.dc);
        ink.paint(g, at, cursor);
    }
    ink.loupe(dst.dc, frame, dst.w, dst.h);
    GdiFlush();
}
} // namespace cf

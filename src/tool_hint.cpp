#include "tool_hint.h"
#include "gate_tokens.h"

namespace cf {
namespace gd = Gdiplus;
void ToolHint::attach(HWND parent) {
    if (window && parent == owner)
        return;
    reset();
    owner = parent;
    window =
        CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                        L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
}

void ToolHint::show(wstring label, RECT strip, int center) {
    if (!window || label.empty() || !IsWindowVisible(owner))
        return;
    const float scale = GetDpiForWindow(owner) / 96.f;
    auto unit = [scale](float n) { return int(std::round(n * scale)); };
    const int gap = unit(gate::tipGap), inset = unit(gate::tipInset);
    const int pad = unit(gate::gap), line = unit(gate::tipLine);
    const auto area = workArea(strip);
    const int limit = min(unit(gate::tipMaxWidth), width(area) - 2 * inset);
    if (limit <= 2 * pad || line < 1)
        return;

    // Measure before choosing a side. These are the same GDI+ surfaces used
    // by the capture toolbar, so painting never touches the desktop pixels.
    gd::FontFamily family(L"Microsoft YaHei UI");
    gd::Font font(family.IsAvailable() ? &family : gd::FontFamily::GenericSansSerif(), gate::body * scale,
                  gd::FontStyleBold, gd::UnitPixel);
    if (font.GetLastStatus() != gd::Ok)
        return;
    gd::StringFormat format;
    format.SetAlignment(gd::StringAlignmentCenter);
    format.SetLineAlignment(gd::StringAlignmentCenter);
    gd::RectF extent;
    {
        gd::Bitmap scratch(1, 1);
        gd::Graphics g(&scratch);
        g.SetTextRenderingHint(gd::TextRenderingHintAntiAliasGridFit);
        g.MeasureString(label.data(), int(label.size()), &font,
                        gd::RectF(0, 0, float(limit - 2 * pad), float(height(area))), &format, &extent);
    }
    const int w = min(limit, 2 * pad + int(std::ceil(extent.Width)));
    const int h = 2 * unit(gate::space) + max(line, int(std::ceil(extent.Height)));
    if (w <= 2 * pad || h + gap + inset > height(area))
        return;
    try {
        image.resize(w, h);
    } catch (const std::runtime_error&) {
        // Failure to allocate an optional hint must not end a capture.
        hide();
        return;
    }
    {
        gd::Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(image.pixels));
        gd::Graphics g(&bmp);
        g.Clear(0);
        g.SetSmoothingMode(gd::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(gd::TextRenderingHintAntiAliasGridFit);
        gd::SolidBrush background(gate::signal), ink(gate::onSignal);
        rounded(g, background, 0, 0, float(w), float(h), gate::radius * scale);
        g.DrawString(label.data(), int(label.size()), &font, gd::RectF(float(pad), 0, float(w - 2 * pad), float(h)),
                     &format, &ink);
    }
    int x = center - w / 2, y = strip.top - gap - h;
    if (MonitorFromRect(&strip, MONITOR_DEFAULTTONULL)) {
        x = clamp<int>(x, area.left + inset, area.right - inset - w);
        if (y < area.top + inset)
            y = strip.bottom + gap;
    }
    POINT dest{x, y}, zero{};
    SIZE size{w, h};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (UpdateLayeredWindow(window, nullptr, &dest, &size, image.dc, &zero, 0, &blend, ULW_ALPHA))
        ShowWindow(window, SW_SHOWNOACTIVATE);
    else
        hide();
}
void ToolHint::hide() {
    if (window)
        ShowWindow(window, SW_HIDE);
}
void ToolHint::reset() {
    if (auto old = std::exchange(window, nullptr))
        DestroyWindow(old);
    owner = nullptr;
    image.release();
}
} // namespace cf

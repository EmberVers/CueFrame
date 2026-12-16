#include "toolbar.h"
#include "gate_tokens.h"

namespace cf {
namespace gd = Gdiplus;
namespace {
using Cmd = ToolbarCommand;
constexpr int inset = 24;
constexpr std::array widths{2, 4, 8, 12, 18};
constexpr std::array opacities{20, 40, 60, 80, 100};
constexpr std::array durations{1, 3, 5, 10, 0};
const auto& stops(Cmd id) {
    return id == Cmd::thickness ? widths : id == Cmd::opacity ? opacities : durations;
}
template <typename Brush> auto& setting(Brush& brush, Cmd id) {
    return id == Cmd::thickness ? brush.width : id == Cmd::opacity ? brush.opacity : brush.seconds;
}
} // namespace

bool Toolbar::isProperty(Cmd c) const {
    return c == Cmd::color || c == Cmd::opacity || c == Cmd::thickness || c == Cmd::duration;
}

void Toolbar::hideProperty() {
    if (!panel)
        return;
    panel.reset();
    items.resize(mainCount);
    popupRect = {};
    resetInteraction();
}

void Toolbar::showProperty(Cmd c, RECT work) {
    hideProperty();
    auto button = std::find_if(items.begin(), items.end(), [c](auto& item) { return item.id == c; });
    if (button == items.end() || !isProperty(c))
        return;
    const auto center = barRect.left + (button->box.left + button->box.right) / 2;
    const int w = u(262), h = u(c == Cmd::color ? 48 : 88), gap = u(6);
    const int x = clamp<int>(center - w / 2, int(work.left), max(int(work.left), int(work.right) - w));
    int y = barRect.bottom + gap;
    if (y + h > work.bottom)
        y = max(int(work.top), int(barRect.top) - gap - h);
    popupRect = rect(x, y, w, h);
    popup.resize(w, h);
    panel = c;
    // All hit targets use strip-local coordinates, including the separate popup HWND.
    int left = x - barRect.left, top = y - barRect.top;
    if (c == Cmd::color) {
        for (int i = 0; i < int(std::size(palette)); ++i)
            items.push_back(
                {Cmd::chooseColor, rect(left + u(5 + 36 * i), top + u(6), u(36), u(36)), paletteNames[i], L"", i});
    } else {
        items.push_back({Cmd::slider, rect(left + u(6), top + u(29), w - 2 * u(6), h - u(31)), {}, {}});
    }
}

void Toolbar::adjustBrush(BrushSettings& brush, int x) const {
    if (!panel || *panel == Cmd::color)
        return;
    const auto& values = stops(*panel);
    const int px = x + barRect.left - popupRect.left - u(inset);
    const double ratio = clamp(double(px) / (popup.w - 2 * u(inset)), 0., 1.);
    setting(brush, *panel) = values[size_t(std::round(ratio * (values.size() - 1)))];
}

void Toolbar::paintProperty(const BrushSettings& brush, const CaptureType& type) {
    if (!panel)
        return;
    gd::Graphics g(popup.dc);
    g.SetSmoothingMode(gd::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(gd::TextRenderingHintAntiAliasGridFit);
    g.Clear(gate::edge);
    gd::SolidBrush bg(gate::floating), accent(gate::signal), muted(gate::muted), rim(gate::strong), rail(gate::edge);
    rounded(g, bg, 1.f, 1.f, float(popup.w - 2), float(popup.h - 2), gate::panelRadius * scale);
    if (*panel == Cmd::color) {
        for (int i = int(mainCount); i < int(items.size()); ++i) {
            const auto& item = items[i];
            const int index = item.sample;
            const float cx = float((item.box.left + item.box.right) / 2 + barRect.left - popupRect.left);
            const float cy = popup.h * .5f;
            if (swatch == index || hover == i) {
                const float h = (swatch == index ? 15 : 14) * scale;
                rounded(g, swatch == index ? rim : muted, cx - h, cy - h, 2 * h, 2 * h, 7 * scale);
                rounded(g, bg, cx - 13 * scale, cy - 13 * scale, 26 * scale, 26 * scale, 6 * scale);
            }
            gd::SolidBrush fill(gd::Color(palette[index] | 0xff000000));
            rounded(g, rail, cx - 12 * scale, cy - 12 * scale, 24 * scale, 24 * scale, 5 * scale);
            rounded(g, fill, cx - 11 * scale, cy - 11 * scale, 22 * scale, 22 * scale, 4 * scale);
            if (swatch == index) {
                gd::Pen tick(index == 6 || index == 3 || index == 0 ? gate::strong : gate::onSignal, scale * 2);
                tick.SetLineJoin(gd::LineJoinRound);
                gd::PointF path[] = {
                    {cx - 5 * scale, cy}, {cx - 1 * scale, cy + 4 * scale}, {cx + 6 * scale, cy - 4 * scale}};
                g.DrawLines(&tick, path, 3);
            }
        }
    } else {
        const auto& values = stops(*panel);
        const auto current = setting(brush, *panel);
        const bool duration = *panel == Cmd::duration, opacity = *panel == Cmd::opacity;
        const int pad = u(inset), span = popup.w - 2 * pad;
        auto at = [&](size_t i) { return pad + int(std::round(double(i) * span / (values.size() - 1))); };
        auto value = [&](int v) -> wstring { return std::to_wstring(v) + (duration ? L"s" : opacity ? L"%" : L""); };
        int pos = at(size_t(std::find(values.begin(), values.end(), current) - values.begin()));
        type.draw(g,
                  duration  ? L"持续时间"
                  : opacity ? L"不透明度"
                            : L"粗细",
                  u(14), u(5), u(82), u(25), gate::caption * scale, gate::strong, false, false);
        const auto label = !current ? L"永久" : value(current) + (duration || opacity ? L"" : L" px");
        type.draw(g, label, u(194), u(5), u(60), u(25), gate::body * scale, gate::signal, true);
        if (!duration) {
            gd::Pen sample(gd::Color((uint32_t(255 * brush.opacity / 100) << 24) | palette[swatch]),
                           brush.width * scale);
            sample.SetStartCap(gd::LineCapRound);
            sample.SetEndCap(gd::LineCapRound);
            g.DrawLine(&sample, u(100), u(18), u(162), u(18));
        }
        float y = float(u(44));
        rounded(g, rail, float(pad), y - 2 * scale, float(span), 4 * scale, 2 * scale);
        if (pos > pad)
            rounded(g, accent, float(pad), y - 2 * scale, float(pos - pad), 4 * scale, 2 * scale);
        for (size_t i = 0; i < values.size(); ++i) {
            int x = at(i);
            bool selected = current == values[i];
            if (selected) {
                g.FillEllipse(&bg, x - 9 * scale, y - 9 * scale, 18 * scale, 18 * scale);
                g.FillEllipse(&accent, x - 7 * scale, y - 7 * scale, 14 * scale, 14 * scale);
                g.FillEllipse(&bg, x - 3 * scale, y - 3 * scale, 6 * scale, 6 * scale);
            } else {
                g.FillEllipse(x < pos ? &accent : &muted, x - 3 * scale, y - 3 * scale, 6 * scale, 6 * scale);
            }
            const auto labelColor = selected ? gate::signal : gate::subtle;
            if (values[i]) {
                type.draw(g, value(values[i]), x - pad, u(57), 2 * pad, u(22), gate::caption * scale, labelColor,
                          selected);
            } else {
                // The embedded numeric font doesn't contain infinity.
                gd::Pen loop(labelColor, 1.6f * scale);
                const float mid = 68 * scale;
                for (float side : {-1.f, 1.f}) {
                    const float reach = side * 10 * scale;
                    g.DrawBezier(&loop, float(x), mid, x + reach, mid - reach * 1.25f, x + reach, mid + reach * 1.25f,
                                 float(x), mid);
                }
            }
        }
    }
    g.Flush(gd::FlushIntentionSync);
}
} // namespace cf

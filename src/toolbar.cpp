#include "toolbar.h"
#include "gate_tokens.h"
namespace cf {
namespace gd = Gdiplus;

int Toolbar::frameRate(Cmd cmd) {
    switch (cmd) {
    case Cmd::fps15:
        return 15;
    case Cmd::fps30:
        return 30;
    case Cmd::fps45:
        return 45;
    case Cmd::fps60:
        return 60;
    default:
        return 0;
    }
}

SIZE Toolbar::measure(const ToolbarModel& model, float factor) {
    hideProperty();
    items.clear();
    dividers.clear();
    const bool showOptions = model.ready() && model.video;
    scale = factor;
    int x = u(gate::space + gate::lineWidth), h = u(gate::button + 2 * (gate::space + gate::lineWidth)),
        button = u(gate::button);
    auto add = [&](Cmd c, const wchar_t* text, const wchar_t* tipText, int n = 0) {
        int w = n ? u(n) : button;
        items.push_back({c, rect(x, u(gate::space + gate::lineWidth), w, button), tipText, text});
        x += w + u(2);
    };
    auto group = [&]() {
        dividers.push_back(x + (u(gate::gap) - u(2)) / 2);
        x += u(gate::gap);
    };
    add(Cmd::grip, L"", L"拖动工具条", 16);
    if (model.observer) {
        const bool standby = model.watching();
        add(Cmd::level, L"", L"旁拍范围", standby ? 106 : 156);
        group();
        if (standby) {
            add(Cmd::microphone, L"", model.mic ? L"关闭旁录麦克风" : L"打开旁录麦克风");
            add(Cmd::systemSound, L"", model.system ? L"关闭旁录系统声音" : L"打开旁录系统声音");
            group();
        }
        add(Cmd::png, L"", model.shotKey ? L"复制旁拍截图   Ctrl+Shift+F11" : L"复制旁拍截图");
        if (standby) {
            add(Cmd::record, L"", L"开始旁录");
            add(Cmd::close, L"", L"关闭旁拍");
        } else {
            add(Cmd::pause, L"", L"暂停旁录");
            add(Cmd::stop, L"", L"结束旁录并复制 MP4");
        }
        return {x - u(2) + u(gate::space + gate::lineWidth), h};
    }
    add(Cmd::level, L"",
        model.ready() ? (model.target ? L"切换跟随窗口与固定区域" : L"拖动内部移动，拖动边缘缩放")
                            : L"录制时长与麦克风电平",
        model.ready() ? 112 : 116);
    group();
    auto withKey = [&](const wchar_t* name, int n) {
        auto key = model.bindings[n].caption();
        return wstring(name) + (key.empty() ? L"" : L"   " + key);
    };
    add(Cmd::point, L"", model.ready() ? L"移动选区" : L"操作桌面 · 冻结时只指示");
    add(Cmd::pen, L"", withKey(L"画笔", 5).c_str());
    add(Cmd::gesture, L"", L"手势识别");
    if (!model.ready() || model.video)
        add(Cmd::lens, L"", L"局部放大");
    group();
    add(Cmd::color, L"", L"画笔颜色");
    add(Cmd::thickness, L"", L"粗细");
    add(Cmd::opacity, L"", L"不透明度");
    add(Cmd::duration, L"", L"持续时间");
    group();
    add(Cmd::undo, L"", L"撤销   Ctrl+Z");
    add(Cmd::redo, L"", L"重做   Ctrl+Y");
    add(Cmd::erase, L"", L"清空所有标注");
    group();
    if (showOptions) {
        add(Cmd::microphone, L"", model.mic ? L"关闭麦克风" : L"打开麦克风");
        add(Cmd::systemSound, L"", model.system ? L"关闭系统声音" : L"打开系统声音");
        x += u(36);
        for (auto cmd : {Cmd::fps15, Cmd::fps30, Cmd::fps45, Cmd::fps60}) {
            const auto label = std::to_wstring(frameRate(cmd));
            add(cmd, label.c_str(), (L"本次录制 · " + label + L" FPS").c_str(), 31);
        }
        group();
    }
    if (model.ready()) {
        add(Cmd::reselect, L"", L"重新选择区域");
        if (model.video) {
            add(Cmd::includeBar, L"", L"录入工具栏");
            add(Cmd::freeze, L"", L"冻结画面");
        }
        add(Cmd::record, L"", model.video ? L"开始录制" : L"录制截图讲解");
        if (!model.video)
            add(Cmd::png, L"", L"复制 PNG · 双击选区或 Enter");
        add(Cmd::close, L"", L"取消 · Esc");
    } else {
        add(Cmd::includeBar, L"", L"录入工具栏");
        add(Cmd::freeze, L"", L"冻结画面");
        add(Cmd::pause, L"", L"暂停录制");
        add(Cmd::stop, L"", withKey(L"完成录制", 4).c_str());
    }
    return {x - u(2) + u(gate::space + gate::lineWidth), h};
}

SIZE Toolbar::fit(const ToolbarModel& model, int available, float factor) {
    // Each button is rounded separately at fractional DPI. Fit the same
    // rectangles we use for painting and hit testing.
    auto size = measure(model, factor);
    const int limit = available - 2 * gate::gap;
    while (size.cx > limit && scale > .55f) {
        size = measure(model, max(.55f, min(scale - .01f, scale * limit / size.cx)));
    }
    return size;
}

void Toolbar::arrange(const ToolbarModel& model, RECT choice, RECT work, float dpi) {
    const auto size = fit(model, width(work), dpi);
    const int w = size.cx, h = size.cy;
    int left = choice.left + (width(choice) - w) / 2;
    int top = choice.bottom + u(10);
    if (top + h > work.bottom)
        top = choice.top - h - u(10);
    if (top < work.top)
        top = model.observer ? choice.top + u(16) : choice.bottom - h - u(16);
    // Show the strip in its recorded position if there is room. Keep a
    // manually placed or oversized toolbar fully usable outside the frame.
    if (model.includeBar && model.recording() && (top >= choice.bottom || top + h <= choice.top) &&
        width(choice) >= w + 2 * u(gate::gap) &&
        height(choice) >= 3 * h)
        top = choice.bottom - h - u(gate::gap);
    if (customBar) {
        left = barRect.left;
        top = barRect.top;
    }
    barRect = rect(clamp<int>(left, work.left, max<long>(work.left, work.right - w)),
                   clamp<int>(top, work.top, max<long>(work.top, work.bottom - h)), w, h);
    strip.resize(w, h);
    mainCount = items.size();
}

bool Toolbar::paint(const ToolbarModel& model, const CaptureType& type) {
    if (!strip.dc)
        return false;
    gd::Graphics g(strip.dc);
    g.SetSmoothingMode(gd::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(gd::TextRenderingHintAntiAliasGridFit);
    g.Clear(gate::edge);
    gd::SolidBrush barFill(gate::floating);
    rounded(g, barFill, 1.f, 1.f, float(strip.w - 2), float(strip.h - 2), float(2 * gate::radius) * scale);
    gd::SolidBrush accent(gate::signal), muted(gate::edge), levelFill(gate::signal), hoverB(gate::buttonHover),
        activeB(gate::highlight), pressB(gate::buttonPressed), mainHover(gate::signalHover);
    gd::Pen separator(gate::edge, float(gate::lineWidth));
    if (model.saving()) {
        type.draw(g, model.meter.ready ? L"正在保存录制…" : L"正在取消录制…", 0, 0, strip.w, strip.h,
                  gate::body * scale, gate::strong);
        return false;
    }
    for (int at : dividers)
        g.DrawLine(&separator, at, strip.h / 2 - u(10), at, strip.h / 2 + u(10));
    bool freeze = model.ready() ? model.frozenStart : model.still;
    bool pause = model.paused;
    for (int j = 0; j < int(mainCount); ++j) {
        auto& item = items[j];
        Cmd id = item.id;
        auto r = item.box;
        int x = r.left, y = r.top, w = width(r), h = height(r), cx = x + w / 2, cy = y + h / 2;
        if (int rateChoice = frameRate(id)) {
            if (id == Cmd::fps15) {
                type.draw(g, L"FPS", x - u(35), y, u(32), h, gate::fine * scale, gate::subtle, true);
                auto total = 4 * w + 3 * u(2);
                gd::SolidBrush track(gate::control);
                rounded(g, track, float(x - u(2)), float(cy - u(13)), float(total + u(4)), float(u(26)),
                        gate::radius * scale);
            }
            bool selected = rateChoice == model.fps;
            if (selected || hover == j) {
                gd::SolidBrush tile(selected ? gate::highlight : gate::buttonHover);
                rounded(g, tile, float(x), float(cy - u(11)), float(w), float(u(22)), gate::radius * scale);
            }
            type.draw(g, item.text, x, y, w, h, gate::body * scale, selected ? gate::signal : gate::ink, selected);
            continue;
        }
        bool active = (panel == id) || (id == Cmd::microphone && model.mic) ||
                      (id == Cmd::systemSound && model.system) ||
                      (id == Cmd::point && model.active == Tool::pointer) ||
                      (id == Cmd::pen && model.active == Tool::pen) ||
                      (id == Cmd::gesture && model.brush.gestures) ||
                      (id == Cmd::lens && model.active == Tool::lens) || (id == Cmd::freeze && freeze) ||
                      (id == Cmd::includeBar && model.includeBar) || (id == Cmd::pause && pause);
        bool primary = (id == Cmd::record && model.video) || id == Cmd::stop || (id == Cmd::png && !model.observer);
        bool dim = disabled(model, id);
        const bool passive = id == Cmd::level && (!model.ready() || !model.target);
        if (!dim && !passive && (active || primary || hover == j))
            rounded(g,
                    primary  ? (down == j    ? pressB
                                : hover == j ? mainHover
                                             : accent)
                    : active ? activeB
                             : hoverB,
                    float(x), float(y), float(w), float(h), scale * gate::radius);
        uint32_t fg = dim          ? gate::disabled
                      : primary    ? gate::onSignal
                      : active     ? gate::signal
                      : hover == j ? gate::strong
                                   : gate::ink;
        gd::Pen p(gd::Color(fg), 1.4f * scale);
        p.SetStartCap(gd::LineCapRound);
        p.SetEndCap(gd::LineCapRound);
        p.SetLineJoin(gd::LineJoinRound);
        gd::SolidBrush solid{gd::Color(fg)};
        auto line = [&](float a, float b, float c, float d) {
            g.DrawLine(&p, cx + a * scale, cy + b * scale, cx + c * scale, cy + d * scale);
        };
        auto ring = [&](int r) { g.DrawEllipse(&p, cx - u(r), cy - u(r), u(2 * r), u(2 * r)); };
        switch (id) {
        case Cmd::includeBar: {
            const float dx = 9 * scale, dy = 8.5f * scale;
            for (float sign : {-1.f, 1.f})
                g.DrawBezier(&p, cx - dx, float(cy), cx - dx * .45f, cy + sign * dy,
                             cx + dx * .45f, cy + sign * dy, cx + dx, float(cy));
            if (model.includeBar)
                g.FillEllipse(&solid, cx - 3.f * scale, cy - 3.f * scale, 6.f * scale, 6.f * scale);
            else {
                ring(3);
                gd::Pen gap(gd::Color(hover == j ? gate::buttonHover : gate::floating), 4.f * scale);
                g.DrawLine(&gap, cx - dx, cy - dy, cx + dx, cy + dy);
                line(-9, -8.5f, 9, 8.5f);
            }
            break;
        }
        case Cmd::microphone:
            g.DrawArc(&p, cx - u(3), cy - u(9), u(6), u(6), 180, 180);
            g.DrawArc(&p, cx - u(3), cy - u(3), u(6), u(6), 0, 180);
            line(-3, -6, -3, 0);
            line(3, -6, 3, 0);
            g.DrawArc(&p, cx - u(6), cy - u(6), u(12), u(12), 0, 180);
            line(0, 6, 0, 9);
            line(-3, 9, 3, 9);
            if (!model.mic)
                line(-8, -8, 8, 8);
            break;
        case Cmd::systemSound:
            line(-8, -3, -5, -3);
            line(-8, -3, -8, 3);
            line(-8, 3, -5, 3);
            line(-5, -3, -1, -7);
            line(-5, 3, -1, 7);
            line(-1, -7, -1, 7);
            if (model.system) {
                g.DrawArc(&p, cx - u(5), cy - u(5), u(10), u(10), -45, 90);
                g.DrawArc(&p, cx - u(8), cy - u(9), u(18), u(18), -42, 84);
            } else {
                line(3, -3, 8, 3);
                line(3, 3, 8, -3);
            }
            break;
        case Cmd::grip:
            for (int row = -1; row <= 1; ++row)
                for (int col : {-1, 1})
                    g.FillEllipse(&muted, cx + u(col * 2 - 1), cy + u(row * 5 - 1), u(2.5f), u(2.5f));
            break;
        case Cmd::level: {
            if (model.watching()) {
                type.draw(g, L"旁拍", x, y, w, h - u(14), gate::body * scale, gate::signal, true);
                auto size = std::to_wstring(model.selectionWidth) + L" × " + std::to_wstring(model.selectionHeight);
                type.draw(g, size, x, y + u(18), w, h - u(18), gate::fine * scale, gate::subtle);
            } else if (model.ready()) {
                wstring info = std::to_wstring(model.selectionWidth) + L" × " + std::to_wstring(model.selectionHeight);
                type.draw(g, info, x, y, w, h - u(14), gate::body * scale, gate::strong, true);
                type.draw(g, model.follow ? L"跟随窗口" : L"固定区域", x, y + u(18), w, h - u(18), gate::fine * scale,
                          gate::subtle);
            } else if (model.meter.present) {
                if (model.observer) {
                    type.draw(g, L"旁录", x, y, u(36), h, gate::body * scale, gate::signal, true);
                    x += u(40);
                }
                auto& met = model.meter;
                int sec = int(met.elapsed / second);
                wchar_t buf[30]{};
                swprintf_s(buf, L"%02d:%02d", sec / 60, sec % 60);
                if (!met.ready)
                    wcscpy_s(buf, L"准备中");
                if (pause) {
                    g.FillRectangle(&solid, x + u(3), cy - u(4), u(2), u(8));
                    g.FillRectangle(&solid, x + u(8), cy - u(4), u(2), u(8));
                } else
                    g.FillEllipse(&accent, x + u(3), cy - u(4), u(8), u(8));
                type.draw(g, buf, x + u(14), y, u(60), h, 14 * scale, gate::strong, true);
                if (model.mic || model.system) {
                    const int lit =
                        pause ? 0 : clamp(int((20 * log10f(max(0.0001f, float(met.level))) + 49) / 8), 0, 6);
                    for (int k = 0; k < 6; ++k) {
                        int hh = u(4 + 2 * k);
                        g.FillRectangle(k < lit ? &levelFill : &muted, x + u(81 + k * 5), cy - hh / 2, u(2.5f), hh);
                    }
                } else {
                    cx = x + u(95);
                    line(-8, -3, -5, -3);
                    line(-8, -3, -8, 3);
                    line(-8, 3, -5, 3);
                    line(-5, -3, -1, -7);
                    line(-5, 3, -1, 7);
                    line(-1, -7, -1, 7);
                    line(3, -3, 8, 3);
                    line(3, 3, 8, -3);
                }
            }
            break;
        }
        case Cmd::point:
            if (model.ready()) {
                gd::GraphicsPath hand;
                handPath(hand, false);
                float k = scale * 0.68f;
                gd::Matrix center(k, 0.f, 0.f, k, cx - 15.5f * k, cy - 15.f * k);
                hand.Transform(&center);
                g.DrawPath(&p, &hand);
                break;
            }
            line(-6, -8, 7, 2);
            line(7, 2, 1, 2);
            line(1, 2, 4, 8);
            line(-6, -8, -5, 7);
            line(-5, 7, -1, 3);
            break;
        case Cmd::pen:
            line(-7, 7, -5, 1);
            line(-5, 1, 4, -8);
            line(4, -8, 8, -4);
            line(8, -4, -1, 5);
            line(-1, 5, -7, 7);
            line(1, -5, 5, -1);
            break;
        case Cmd::gesture: {
            // A short freehand arc turns into a four-point sparkle.
            auto state = g.Save();
            g.TranslateTransform(float(cx), float(cy));
            g.ScaleTransform(scale, scale);
            gd::Pen curve(fg, 1.5f);
            curve.SetStartCap(gd::LineCapRound);
            curve.SetEndCap(gd::LineCapRound);
            g.DrawBezier(&curve, -8.f, 7.f, -2.f, 7.f, -8.f, -4.f, -2.f, -3.f);
            g.DrawBezier(&curve, -2.f, -3.f, 1.f, -2.f, -5.f, 8.f, 6.f, 4.f);
            gd::PointF star[] = {{5,-10},{6.25f,-6.25f},{10,-5},{6.25f,-3.75f},
                                 {5,0},{3.75f,-3.75f},{0,-5},{3.75f,-6.25f}};
            g.FillPolygon(&solid, star, 8);
            g.Restore(state);
            break;
        }
        case Cmd::thickness:
            for (int i = 0; i < 3; ++i) {
                p.SetWidth(scale * (1.2f + 1.25f * i));
                line(-7, -6 + 5.5f * i, 7, -6 + 5.5f * i);
            }
            break;
        case Cmd::opacity:
            ring(8);
            g.FillPie(&solid, cx - u(8), cy - u(8), u(16), u(16), 90, 180);
            break;
        case Cmd::duration:
            ring(8);
            line(0, -4.5f, 0, 0);
            line(0, 0, 3.5f, 2.5f);
            if (model.brush.seconds && !dim) {
                g.FillEllipse(&accent, cx + u(4), cy - u(9), u(6), u(6));
            }
            break;
        case Cmd::lens:
            g.DrawEllipse(&p, cx - u(8), cy - u(8), u(12), u(12));
            line(3, 3, 8, 8);
            line(-5, -2, 1, -2);
            line(-2, 1, -2, -5);
            break;
        case Cmd::color: {
            // A painter's palette with a flat ink sample below it. Keep
            // round record symbols exclusive to capture and its live status.
            auto path = g.Save();
            g.TranslateTransform(float(cx), float(cy - 2 * scale));
            g.ScaleTransform(scale, scale);
            gd::Pen edge(gd::Color(fg), 1.4f);
            gd::GraphicsPath shape;
            shape.AddBezier(-8.f, 0.f, -8.f, -9.f, 3.f, -10.f, 7.f, -4.f);
            shape.AddBezier(7.f, -4.f, 10.f, 0.f, 6.f, 4.f, 3.f, 2.f);
            shape.AddBezier(3.f, 2.f, 0.f, 0.f, -1.f, 3.f, 1.f, 5.f);
            shape.AddBezier(1.f, 5.f, 3.f, 9.f, -8.f, 7.f, -8.f, 0.f);
            g.DrawPath(&edge, &shape);
            for (auto pt : {POINT{-5, 0}, POINT{-3, -4}, POINT{1, -5}, POINT{5, -2}})
                g.FillEllipse(&solid, pt.x - 1.1f, pt.y - 1.1f, 2.2f, 2.2f);
            g.Restore(path);
            gd::SolidBrush ink(gd::Color(dim ? gate::disabled : (palette[swatch] | 0xff000000)));
            rounded(g, muted, cx - 10 * scale, cy + 6 * scale, 20 * scale, 5 * scale, 2 * scale);
            rounded(g, ink, cx - 9 * scale, cy + 7 * scale, 18 * scale, 3 * scale, scale);
            break;
        }
        case Cmd::redo:
            line(7, -3, 2, -8);
            line(7, -3, 2, 2);
            line(7, -3, -2, -3);
            g.DrawArc(&p, cx - u(7), cy - u(3), u(10), u(10), -90, -180);
            line(-2, 7, 4, 7);
            break;
        case Cmd::undo:
            line(-7, -3, -2, -8);
            line(-7, -3, -2, 2);
            line(-7, -3, 2, -3);
            g.DrawArc(&p, cx - u(3), cy - u(3), u(10), u(10), -90, 180);
            line(2, 7, -4, 7);
            break;
        case Cmd::erase:
            line(-7, -5, 7, -5);
            line(-2, -8, 2, -8);
            line(-5, -2, -4, 7);
            line(-4, 7, 4, 7);
            line(4, 7, 5, -2);
            line(0, -1, 0, 4);
            break;
        case Cmd::close:
            line(-5, -5, 5, 5);
            line(-5, 5, 5, -5);
            break;
        case Cmd::pause:
            if (pause) {
                line(-4, -7, 6, 0);
                line(6, 0, -4, 7);
                line(-4, 7, -4, -7);
            } else {
                p.SetWidth(3 * scale);
                line(-3, -6, -3, 6);
                line(3, -6, 3, 6);
            }
            break;
        case Cmd::reselect:
            // Broken corners distinguish selecting an area from drawing a box.
            for (int a : {-1, 1})
                for (int b : {-1, 1}) {
                    line(8 * a, 3 * b, 8 * a, 7 * b);
                    line(8 * a, 7 * b, 4 * a, 7 * b);
                }
            line(-3, 0, 3, 0);
            line(0, -3, 0, 3);
            break;
        case Cmd::freeze:
            for (int i = 0; i < 6; i++) {
                float a = i * 3.14159265f / 3;
                float dx = sinf(a), dy = cosf(a);
                line(0, 0, 9 * dx, 9 * dy);
                for (int side : {-1, 1})
                    line(5 * dx, 5 * dy, 7 * dx + side * 2.4f * dy, 7 * dy - side * 2.4f * dx);
            }
            break;
        case Cmd::record: {
            p.SetWidth(1.7f * scale);
            ring(9);
            gd::SolidBrush recordDot(primary ? gate::onSignal : gate::danger);
            g.FillEllipse(&recordDot, cx - 5.5f * scale, cy - 5.5f * scale, 11 * scale, 11 * scale);
            break;
        }
        case Cmd::png:
            line(-9, -5, -4, -5);
            line(-4, -5, -2, -8);
            line(-2, -8, 2, -8);
            line(2, -8, 4, -5);
            line(4, -5, 9, -5);
            line(9, -5, 9, 7);
            line(9, 7, -9, 7);
            line(-9, 7, -9, -5);
            g.DrawEllipse(&p, cx - 4 * scale, cy - 3 * scale, 8 * scale, 8 * scale);
            break;
        case Cmd::stop:
            rounded(g, solid, cx - 6 * scale, cy - 6 * scale, 12 * scale, 12 * scale, 2 * scale);
            break;
        default:
            break;
        }
    }
    if (auto area = noticeBounds(model); width(area) > 0) {
        rounded(g, muted, float(area.left + u(4)), 5 * scale, float(width(area) - u(8)), float(strip.h - u(10)),
                gate::radius * scale);
        type.draw(g, wide(notice), area.left, 0, width(area), strip.h, gate::body * scale, gate::signalHover);
    }
    const bool publish = model.includeBar && model.recording();
    if (publish)
        g.Flush(gd::FlushIntentionSync);
    return publish;
}

RECT Toolbar::noticeBounds(const ToolbarModel& model) const {
    if (!noticeUntil || now() >= noticeUntil)
        return {};
    if (model.observer)
        return {};
    // Keep elapsed time, freeze, pause and stop visible and usable throughout a take.
    if (model.recording() && dividers.size() >= 2)
        return {dividers.front(), 0, dividers.back(), strip.h};
    return rect(0, 0, strip.w, strip.h);
}

bool Toolbar::disabled(const ToolbarModel& model, Cmd command) const {
    if (model.saving())
        return true;
    if (model.paused && !(model.observer && command == Cmd::png) && command != Cmd::includeBar &&
        command != Cmd::pause && command != Cmd::stop &&
        command != Cmd::grip && command != Cmd::level)
        return true;
    return (command == Cmd::undo && !model.canUndo) || (command == Cmd::redo && !model.canRedo) ||
           (command == Cmd::erase && !model.hasInk);
}

wstring Toolbar::tooltip(const ToolbarModel& model, const Item& item) const {
    const bool preparing = model.ready();
    auto keyed = [&](wstring text, int n) {
        auto key = model.bindings[n].caption();
        return key.empty() ? text : text + L"   " + key;
    };
    switch (item.id) {
    case Cmd::includeBar:
        return model.includeBar ? L"不录入工具栏" : L"录入工具栏";
    case Cmd::record: {
        wstring text = model.observer     ? L"开始旁录 · " + std::to_wstring(model.fps) + L" FPS"
                       : model.video ? L"开始录制"
                                   : L"录制截图讲解";
        text += model.mic ? (model.system ? L" · 麦克风和系统声音" : L" · 麦克风")
                           : (model.system ? L" · 仅系统声音" : L" · 静音");
        return model.video && !model.observer ? text + L"   Enter" : text;
    }
    case Cmd::freeze:
        if (preparing)
            return model.frozenStart ? L"从实时画面开始录制" : L"以冻结画面开始录制";
        return keyed(model.still ? L"恢复实时画面" : L"冻结画面", 2);
    case Cmd::pause:
        if (model.observer)
            return model.paused ? L"继续旁录" : L"暂停旁录";
        return keyed(model.paused ? L"继续录制" : L"暂停录制", 3);
    case Cmd::level:
        if (model.watching())
            return L"只拍框内 · 可直接操作 CueFrame";
        if (preparing) {
            if (model.target)
                return model.follow ? L"切换为固定区域" : L"切换为跟随窗口";
            return item.tip;
        }
        if (model.paused)
            return L"已暂停";
        if (model.mic && model.meter.present && model.meter.silent)
            return L"麦克风暂时没有输入";
        return model.mic ? (model.system ? L"麦克风电平 · 系统声音已开启" : L"麦克风电平")
                          : (model.system ? L"仅录系统声音" : L"静音录制");
    case Cmd::gesture:
        return model.brush.gestures ? L"关闭手势识别" : L"开启手势识别";
    case Cmd::color:
        return wstring(L"画笔颜色 · ") + paletteNames[swatch];
    case Cmd::thickness:
        return L"粗细 · " + std::to_wstring(model.brush.width) + L" px";
    case Cmd::opacity:
        return L"不透明度 · " + std::to_wstring(model.brush.opacity) + L"%";
    case Cmd::duration:
        return model.brush.seconds ? L"持续时间 · " + std::to_wstring(model.brush.seconds) + L" 秒"
                                   : L"持续时间 · 永久";
    default:
        break;
    }
    return item.tip;
}

int Toolbar::hit(const ToolbarModel& model, POINT p) const {
    auto covered = noticeBounds(model);
    if (PtInRect(&covered, p))
        return -1;
    for (int i = 0; i < int(items.size()); ++i)
        if (PtInRect(&items[i].box, p) && !disabled(model, items[i].id))
            return i;
    return -1;
}

} // namespace cf

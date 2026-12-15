#include "overlay.h"
#include "window_capture.h"
#include "gate_tokens.h"
#include "region_capture.h"
namespace cf {
namespace gd = Gdiplus;
static constexpr uint32_t palette[] = {0xff573e, 0xffcb49, 0x3dd7aa, 0x549bff, 0xd988ff, 0xffffff, 0x171a22};
static constexpr const wchar_t* paletteNames[] = {L"珊瑚红", L"金黄", L"薄荷绿", L"天蓝", L"紫色", L"白色", L"黑色"};
static_assert(std::size(palette) == std::size(paletteNames));
static constexpr wchar_t overlayClass[] = L"CueFrame.InkSurface";
static constexpr wchar_t observerClass[] = L"CueFrame.Observer";
static constexpr Binding shotBinding{MOD_CONTROL | MOD_SHIFT, VK_F11};
static constexpr int shotId = 74;
static constexpr UINT timerId = 31, hintTimer = 32;
static constexpr uint32_t translucent(uint32_t rgb, BYTE alpha) {
    return (rgb & 0xffffffu) | uint32_t(alpha) << 24;
}
static COLORREF windowsColor(uint32_t rgb) {
    return RGB(rgb >> 16, rgb >> 8, rgb);
}
// The opaque canvas and its toolbar sit above one click-through tint.
// The same opacity is used while dragging. Only this small window object
// changes on confirm, never the source image or its annotation layer.
SelectionShade::~SelectionShade() {
    reset();
}
void SelectionShade::reset() {
    if (auto h = std::exchange(window, nullptr))
        DestroyWindow(h);
}
void SelectionShade::showBehind(HWND canvas, RECT bounds) {
    static constexpr wchar_t name[] = L"CueFrame.SelectionShade";
    static const ATOM atom = [] {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = name;
        wc.lpfnWndProc = DefWindowProcW;
        wc.hbrBackground = CreateSolidBrush(windowsColor(color));
        auto id = RegisterClassW(&wc);
        if (!id)
            DeleteObject(wc.hbrBackground);
        return id;
    }();
    if (!atom)
        return;
    if (!window)
        window =
            CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                            name, L"", WS_POPUP, bounds.left, bounds.top, width(bounds), height(bounds), nullptr,
                            nullptr, GetModuleHandleW(nullptr), nullptr);
    // Don't block the picker if a desktop compositor is unavailable.
    if (!window || !SetLayeredWindowAttributes(window, 0, opacity, LWA_ALPHA) ||
        !SetWindowPos(window, canvas, bounds.left, bounds.top, width(bounds), height(bounds),
                      SWP_NOACTIVATE | SWP_SHOWWINDOW)) {
        reset();
        return;
    }
    RedrawWindow(window, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_UPDATENOW);
}
static void place(HWND wnd, RECT r, bool show = true) {
    SetWindowPos(wnd, HWND_TOPMOST, r.left, r.top, width(r), height(r), SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : 0));
}
static POINT mouseScreen() {
    POINT p{};
    GetCursorPos(&p);
    return p;
}
static RECT intersect(RECT a, RECT b) {
    RECT r{};
    IntersectRect(&r, &a, &b);
    return r;
}
static RECT local(RECT r, RECT relative) {
    OffsetRect(&r, -relative.left, -relative.top);
    return r;
}
Overlay::~Overlay() {
    closing = true;
    shade.reset();
    recorder.reset();
    hotkeys(false);
    tip.reset();
    if (bar)
        DestroyWindow(bar);
    if (rootWnd)
        DestroyWindow(rootWnd);
}
void Overlay::begin(bool video, Settings s, std::function<void(Result)> cb) {
    done = std::move(cb);
    config = s;
    wantVideo = video;
    world = desktop();
    if (!sheet.dc) {
        DwmFlush();
        sheet.grab(world);
    }
    EnumWindows(
        [](HWND hwnd, LPARAM p) -> BOOL {
            auto& self = *reinterpret_cast<Overlay*>(p);
            RECT r;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if ((pid == GetCurrentProcessId() && hwnd != self.subject) || !windowBox(hwnd, r) ||
                GetShellWindow() == hwnd || GetDesktopWindow() == hwnd)
                return TRUE;
            auto ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if (ex & WS_EX_TRANSPARENT)
                return TRUE;
            wchar_t name[100]{};
            GetClassNameW(hwnd, name, 100);
            if (!wcscmp(name, L"WorkerW") || !wcscmp(name, L"Progman") || !wcscmp(name, L"Shell_TrayWnd"))
                return TRUE;
            r = intersect(r, self.world);
            if (width(r) >= 32 && height(r) >= 32)
                self.windows.push_back({hwnd, r});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(this));
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = dispatch;
    wc.lpszClassName = subject ? observerClass : overlayClass;
    wc.style = CS_DBLCLKS;
    RegisterClassExW(&wc);
    rootWnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName,
                              subject ? L"CueFrame · 旁拍范围" : L"CueFrame · 选择范围", WS_POPUP, world.left,
                              world.top, width(world), height(world), nullptr, nullptr, wc.hInstance, this);
    if (!rootWnd)
        throw std::runtime_error("无法启动选区工具");
    bar = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName,
                          subject ? L"CueFrame · 旁拍" : L"CueFrame · 工具条", WS_POPUP, 0, 0, 1, 1, rootWnd, nullptr,
                          wc.hInstance, this);
    if (!bar)
        throw std::runtime_error("无法启动录制工具条");
    tip.attach(bar);
    scale = GetDpiForWindow(rootWnd) / 96.f;
    choose(mouseScreen());
    drawSelection();
    place(rootWnd, world);
    SetForegroundWindow(rootWnd);
    SetFocus(rootWnd);
    SetTimer(rootWnd, timerId, 20, nullptr);
}
void Overlay::observe(HWND host, Settings s, std::function<void(const fs::path&)> copy,
                      std::function<void(Result)> cb) {
    subject = host;
    copyShot = std::move(copy);
    s.follow = false;
    begin(true, s, std::move(cb));
}
void Overlay::excludeObserver(const Overlay* other) {
    // Freeze the handle list before starting the worker. A new observer cannot
    // be opened while a normal picker or recording exists.
    if (recorder)
        return;
    auto extra = other ? other->surfaces() : std::array<HWND, 3>{};
    std::copy(extra.begin(), extra.end(), scene.controls.begin() + 3);
}
void Overlay::showObserver(bool visible, const Overlay* primary) {
    if (!subject || !running() || selecting() || saving())
        return;
    subjectBar = primary ? primary->bar : nullptr;
    if (!visible) {
        hint(-1);
        ShowWindow(bar, SW_HIDE);
        ShowWindow(rootWnd, SW_HIDE);
    } else {
        place(rootWnd, choice);
        place(bar, barRect);
    }
}
void Overlay::raiseObserver() {
    // A new full-screen picker must not bury the only stop button. Leave
    // unrelated applications, menus, pointer capture and keyboard focus alone.
    if (!IsWindowVisible(bar) || items.empty())
        return;
    RECT other{}, overlap{};
    if (!customBar && subjectBar && IsWindowVisible(subjectBar) && GetWindowRect(subjectBar, &other) &&
        IntersectRect(&overlap, &barRect, &other)) {
        const auto bounds = workArea(barRect);
        const int h = height(barRect), gap = u(gate::gap);
        int top = other.top - h - gap;
        if (top < bounds.top)
            top = other.bottom + gap;
        if (top >= bounds.top && top + h <= bounds.bottom) {
            hint(-1);
            OffsetRect(&barRect, 0, top - barRect.top);
            place(bar, barRect);
        }
    }
    POINT at{barRect.right - width(items.back().box) / 2 - u(gate::space), barRect.top + height(barRect) / 2};
    HWND top = WindowFromPoint(at);
    DWORD pid{};
    if (top && top != bar && top != tip.handle() && GetWindowThreadProcessId(top, &pid) &&
        pid == GetCurrentProcessId())
        place(bar, barRect);
}
void Overlay::watch() {
    // Only the initial picker freezes the desktop. From now on the original
    // CueFrame remains interactive, even under the outline of the watched area.
    view = View::watching;
    target = nullptr;
    scene.area = choice;
    scene.ink.dpi = scale;
    drag = false;
    selection.release();
    sheet.release();
    ShowWindow(rootWnd, SW_HIDE);
    SetWindowLongPtrW(rootWnd, GWL_EXSTYLE,
                      WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    paintBoard();
    place(rootWnd, choice);
    shotKey = std::find(bindings.begin(), bindings.end(), shotBinding) == bindings.end() &&
              shotBinding.bind(rootWnd, shotId);
    layout();
}
void Overlay::readObservedFrame(Surface& frame) {
    try {
        RegionCapture capture(choice, surfaces());
        capture.read(frame);
    } catch (const std::runtime_error&) {
        // A failure of the region filter may be the very bug being reported.
        // Only for an explicit photo, conceal our controls and sample the same
        // rectangle through the ordinary PNG path. Never widen the selection.
        const auto primaryBar = subjectBar;
        showObserver(false);
        try {
            DwmFlush();
            frame.grab(choice);
        } catch (...) {
            showObserver(true);
            subjectBar = primaryBar;
            throw;
        }
        showObserver(true);
        subjectBar = primaryBar;
    }
}
void Overlay::snapshot() {
    if (!subject || (view != View::watching && view != View::recording))
        return;
    try {
        Surface frame;
        if (recorder && !scene.paused) {
            std::shared_ptr<Surface> latest;
            {
                std::lock_guard guard(scene.lock);
                latest = scene.latest;
            }
            if (!latest)
                throw std::runtime_error("正在准备画面");
            frame.copy(*latest);
        } else {
            // During a pause the last movie frame can be arbitrarily old.
            readObservedFrame(frame);
        }
        auto path = clipName(false);
        frame.png(path);
        copyShot(path);
        notify("已复制 PNG");
    } catch (const std::exception& e) {
        notify(e.what());
    }
}
void Overlay::choose(POINT pos) {
    mouse = pos;
    target = nullptr;
    if (drag) {
        choice = intersect(
            {min(origin.x, pos.x), min(origin.y, pos.y), max(origin.x, pos.x) + 1, max(origin.y, pos.y) + 1}, world);
        return;
    }
    for (auto& c : windows)
        if (PtInRect(&c.area, pos)) {
            target = c.hwnd;
            choice = c.area;
            return;
        }
    MONITORINFO i{sizeof(i)};
    GetMonitorInfoW(MonitorFromPoint(pos, MONITOR_DEFAULTTONEAREST), &i);
    choice = intersect(world, i.rcMonitor);
}
static void tint(HDC dest, int x, int y, int w, int h, Surface& mask, BYTE opacity) {
    BLENDFUNCTION alpha{AC_SRC_OVER, 0, opacity, 0};
    AlphaBlend(dest, x, y, w, h, mask.dc, 0, 0, 1, 1, alpha);
}
void Overlay::drawSelection() {
    auto r = local(choice, world);
    int x = clamp(int(mouse.x - world.left), 0, sheet.w - 1), y = clamp(int(mouse.y - world.top), 0, sheet.h - 1);
    selection.copy(sheet);
    Surface mask(1, 1);
    mask.pixels[0] = SelectionShade::color;
    int mark = SaveDC(selection.dc);
    ExcludeClipRect(selection.dc, r.left, r.top, r.right, r.bottom);
    tint(selection.dc, 0, 0, sheet.w, sheet.h, mask, SelectionShade::opacity);
    RestoreDC(selection.dc, mark);
    RECT monitor;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(mouse, MONITOR_DEFAULTTONEAREST), &mi);
    monitor = local(mi.rcMonitor, world);
    const int z = u(10), size = z * 15, box = size + u(12), panel = size + u(65);
    int px = x + u(26) + box > monitor.right ? x - box - u(26) : x + u(26);
    int py = y + u(23) + panel > monitor.bottom ? y - panel - u(23) : y + u(23);
    px = clamp(px, 0, max(0, sheet.w - box));
    py = clamp(py, 0, max(0, sheet.h - panel));
    {
        gd::Graphics g(selection.dc);
        g.SetSmoothingMode(gd::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(gd::TextRenderingHintAntiAliasGridFit);
        gd::SolidBrush dark(gd::Color(translucent(gate::floating, 246)));
        gd::Pen border(gd::Color(gate::signal), gate::wire * scale);
        g.DrawRectangle(&border, int(r.left) + 1, int(r.top) + 1, max(0, width(r) - 2), max(0, height(r) - 2));

        rounded(g, dark, float(px), float(py), float(box), float(panel), gate::panelRadius * scale);
        uint32_t rgb = sheet.pixels[y * sheet.w + x] & 0xffffff;
        wchar_t code[32];
        swprintf_s(code, L"#%06X", rgb);
        gd::SolidBrush dot{gd::Color(rgb | 0xff000000)};
        g.FillEllipse(&dot, px + u(39), py + size + u(41), u(11), u(11));
        type.draw(g, code, px + u(58), py + size + u(33), u(86), u(24), gate::body * scale, gate::ink, false, false,
                  L"Consolas");
        type.draw(g, std::to_wstring(width(r)) + L" × " + std::to_wstring(height(r)), px, py + size + u(10), box,
                  u(24), gate::title * scale, gate::strong, true);
    }
    int left = px + u(6), top = py + u(6);
    SetStretchBltMode(selection.dc, COLORONCOLOR);
    StretchBlt(selection.dc, left, top, size, size, sheet.dc, x - 7, y - 7, 15, 15, SRCCOPY);
    {
        gd::Graphics g(selection.dc);
        gd::Pen pen(gd::Color(gate::signal), gate::wire * scale);
        gd::Pen line(gd::Color(translucent(gate::strong, 186)), 1.f);
        int a = left + z * 7, b = top + z * 7;
        g.DrawLine(&line, a + z / 2, top, a + z / 2, b);
        g.DrawLine(&line, a + z / 2, b + z, a + z / 2, top + size);
        g.DrawLine(&line, left, b + z / 2, a, b + z / 2);
        g.DrawLine(&line, a + z, b + z / 2, left + size, b + z / 2);
        g.DrawRectangle(&pen, a, b, z, z);
    }
    InvalidateRect(rootWnd, nullptr, FALSE);
}
void Overlay::confirm() {
    if (width(choice) < 8 || height(choice) < 8) {
        drag = false;
        choose(mouse);
        drawSelection();
        return;
    }
    if (subject) {
        watch();
        return;
    }
    view = View::ready;
    follow = config.follow && target;
    frozenStart = !wantVideo;
    scene.area = choice;
    scene.window = follow ? target : nullptr;
    scene.ink.dpi = scale;
    scene.ink.active = wantVideo ? Tool::pointer : Tool::pen;
    scene.still = std::make_shared<Surface>();
    scene.still->crop(sheet, local(choice, world));
    selection.release();
    drag = false;
    shade.showBehind(rootWnd, world);
    ShowWindow(rootWnd, SW_HIDE);
    // Keep the confirmed area in the same ordinary paint path as the
    // picker. A desktop-wide capture exclusion also hides it from a remote user.
    place(rootWnd, choice, false);
    paintBoard();
    place(rootWnd, choice);
    layout();
    SetForegroundWindow(rootWnd);
    SetFocus(rootWnd);
    updateInput();
}
// A second launch can arrive after the picker lost focus. Keep the exact
// selected image and strokes in memory until the user decides what to do.
void Overlay::park() {
    if (!ready() || parkedSelection)
        return;
    commitTap();
    completingTap = false;
    parkedSelection = true;
    paletteOpen = false;
    shade.reset();
    hint(-1);
    if (GetCapture() == rootWnd || GetCapture() == bar)
        ReleaseCapture();
    scene.ink.end(now());
    down = hover = -1;
    edge = 0;
    ShowWindow(bar, SW_HIDE);
    ShowWindow(rootWnd, SW_HIDE);
}
void Overlay::resume() {
    if (!ready() || !parkedSelection)
        return;
    parkedSelection = false;
    shade.showBehind(rootWnd, world);
    paintBoard();
    place(rootWnd, choice);
    customBar = false;
    layout();
    SetForegroundWindow(rootWnd);
    SetFocus(rootWnd);
}
void Overlay::revealTools() {
    if (!bar || !recorder || closing)
        return;
    // Keep the captured area, tool, pause state and clock unchanged.
    auto pt = mouseScreen();
    auto wa = workArea(rect(pt.x, pt.y, 1, 1));
    const int w = width(barRect), h = height(barRect);
    const int x = clamp<int>(pt.x - w / 2, wa.left, max<LONG>(wa.left, wa.right - w));
    const int y = clamp<int>(pt.y + u(18), wa.top, max<LONG>(wa.top, wa.bottom - h));
    barRect = rect(x, y, w, h);
    customBar = true;
    hint(-1);
    place(bar, barRect);
    paintBar();
}
void Overlay::selectAgain() {
    tap.reset();
    completingTap = false;
    paletteOpen = false;
    shade.reset();
    hint(-1);
    ShowWindow(bar, SW_HIDE);
    ShowWindow(rootWnd, SW_HIDE);
    SetWindowLongPtrW(rootWnd, GWL_EXSTYLE, WS_EX_TOPMOST | WS_EX_TOOLWINDOW);
    view = View::selection;
    scene.ink = Ink{};
    scene.still.reset();
    customBar = false;
    choose(mouseScreen());
    drawSelection();
    place(rootWnd, world);
    SetForegroundWindow(rootWnd);
    SetFocus(rootWnd);
}
void Overlay::adjust(RECT r) {
    if (r.left < world.left || r.right > world.right || r.top < world.top || r.bottom > world.bottom ||
        width(r) < 8 || height(r) < 8)
        return;
    for (auto& stroke : scene.ink.strokes)
        for (auto& p : stroke.points) {
            p.x += choice.left - r.left;
            p.y += choice.top - r.top;
        }
    scene.area = choice = r;
    target = nullptr;
    follow = false;
    scene.window = nullptr;
    scene.still->crop(sheet, local(choice, world));
    place(rootWnd, choice);
    paintBoard();
    layout();
}
int Overlay::handleAt(POINT p) {
    if (view != View::ready)
        return 0;
    int hit = 0, b = u(8);
    if (p.x < b)
        hit |= 1;
    else if (p.x >= width(choice) - b)
        hit |= 2;
    if (p.y < b)
        hit |= 4;
    else if (p.y >= height(choice) - b)
        hit |= 8;
    return hit;
}

bool Overlay::dismissPalette() {
    if (!paletteOpen)
        return false;
    paletteOpen = false;
    layout();
    return true;
}

RECT Overlay::noticeBounds() const {
    if (!noticeUntil || now() >= noticeUntil)
        return {};
    if (subject)
        return {};
    // Keep elapsed time, freeze, pause and stop visible and usable throughout a take.
    if (view == View::recording && dividers.size() >= 2)
        return {dividers.front(), 0, dividers.back(), strip.h};
    return rect(0, 0, strip.w, strip.h);
}

SIZE Overlay::measureTools(float factor) {
    items.clear();
    dividers.clear();
    const bool showOptions = view == View::ready && wantVideo;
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
    if (subject) {
        const bool standby = view == View::watching;
        add(Cmd::level, L"", L"旁拍范围", standby ? 106 : 156);
        group();
        if (standby) {
            add(Cmd::microphone, L"", config.mic ? L"关闭旁录麦克风" : L"打开旁录麦克风");
            add(Cmd::systemSound, L"", config.system ? L"关闭旁录系统声音" : L"打开旁录系统声音");
            group();
        }
        add(Cmd::png, L"", shotKey ? L"复制旁拍截图   Ctrl+Shift+F11" : L"复制旁拍截图");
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
        view == View::ready ? (target ? L"切换跟随窗口与固定区域" : L"固定选区 · 拖边缘微调，方向键移动")
                            : L"录制时长与麦克风电平",
        view == View::ready ? 112 : 116);
    group();
    const auto toolCount = (view == View::ready && !wantVideo) ? 5 : 7;
    const int step = button + u(2);
    auto withKey = [&](const wchar_t* name, int n) {
        auto key = bindings[n].caption();
        return wstring(name) + (key.empty() ? L"" : L"   " + key);
    };
    if (paletteOpen) {
        // Reuse the ink slots. Neither the strip nor its recording controls
        // move, and the palette never needs a second window on top of a video.
        int start = x;
        for (size_t i = 0; i < std::size(palette); ++i) {
            int right = start + int((i + 1) * toolCount * step / std::size(palette));
            items.push_back({Cmd::chooseColor, rect(x, u(gate::space + gate::lineWidth), right - x - u(2), button),
                             paletteNames[i], L"", int(i)});
            x = right;
        }
    } else {
        add(Cmd::point, L"", view == View::ready ? L"移动选区" : L"操作桌面 · 冻结时只指示");
        add(Cmd::pen, L"", withKey(L"画笔", 5).c_str());
        add(Cmd::arrow, L"", L"箭头");
        add(Cmd::box, L"", L"方框");
        add(Cmd::marker, L"", L"荧光笔");
        if (toolCount == 7) {
            add(Cmd::laser, L"", L"临时笔 · 3 秒渐隐");
            add(Cmd::lens, L"", L"局部放大");
        }
    }
    add(Cmd::color, L"", paletteOpen ? L"收起调色板" : L"画笔颜色");
    group();
    add(Cmd::undo, L"", L"撤销最后一笔");
    add(Cmd::erase, L"", L"清空所有标注");
    group();
    if (showOptions) {
        add(Cmd::microphone, L"", config.mic ? L"关闭麦克风" : L"打开麦克风");
        add(Cmd::systemSound, L"", config.system ? L"关闭系统声音" : L"打开系统声音");
        x += u(36);
        for (auto cmd : {Cmd::fps15, Cmd::fps30, Cmd::fps45, Cmd::fps60}) {
            const auto label = std::to_wstring(frameRate(cmd));
            add(cmd, label.c_str(), (L"本次录制 · " + label + L" FPS").c_str(), 31);
        }
        group();
    }
    if (view == View::ready) {
        add(Cmd::reselect, L"", L"重新选择区域");
        if (wantVideo) {
            add(Cmd::includeBar, L"", L"录入工具栏");
            add(Cmd::freeze, L"", L"冻结画面");
        }
        add(Cmd::record, L"", wantVideo ? L"开始录制" : L"录制截图讲解");
        if (!wantVideo)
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
SIZE Overlay::fitTools(int available, float factor) {
    // Each button is rounded separately at fractional DPI. Fit the same
    // rectangles we use for painting and hit testing, including the palette.
    auto size = measureTools(factor);
    const int limit = available - 2 * gate::gap;
    while (size.cx > limit && scale > .55f) {
        size = measureTools(max(.55f, min(scale - .01f, scale * limit / size.cx)));
    }
    return size;
}
void Overlay::layout() {
    hint(-1);
    hover = down = -1;
    const auto work = workArea(choice);
    const auto size = fitTools(width(work), GetDpiForWindow(rootWnd) / 96.f);
    const int w = size.cx, h = size.cy;
    int left = choice.left + (width(choice) - w) / 2;
    int top = choice.bottom + u(10);
    if (top + h > work.bottom)
        top = choice.top - h - u(10);
    if (top < work.top)
        top = subject ? choice.top + u(16) : choice.bottom - h - u(16);
    // Show the strip in its recorded position if there is room. Keep a
    // manually placed or oversized toolbar fully usable outside the frame.
    if (includeToolbar && view == View::recording && (top >= choice.bottom || top + h <= choice.top) &&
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
    paintBar();
    SetWindowRgn(bar, CreateRoundRectRgn(0, 0, w + 1, h + 1, u(4 * gate::radius), u(4 * gate::radius)), TRUE);
    place(bar, barRect);
    UpdateWindow(bar);
}
void Overlay::paintBar() {
    if (!strip.dc)
        return;
    gd::Graphics g(strip.dc);
    g.SetSmoothingMode(gd::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(gd::TextRenderingHintAntiAliasGridFit);
    g.Clear(gate::edge);
    gd::SolidBrush barFill(gate::floating);
    rounded(g, barFill, 1.f, 1.f, float(strip.w - 2), float(strip.h - 2), float(2 * gate::radius) * scale);
    gd::SolidBrush accent(gate::signal), muted(gate::edge), levelFill(gate::signal), hoverB(gate::buttonHover),
        activeB(gate::highlight), pressB(gate::buttonPressed), mainHover(gate::signalHover);
    gd::Pen separator(gate::edge, float(gate::lineWidth));
    if (view == View::saving) {
        type.draw(g, L"正在保存并检查录制…", 0, 0, strip.w, strip.h, gate::body * scale, gate::strong);
        InvalidateRect(bar, nullptr, FALSE);
        return;
    }
    for (int at : dividers)
        g.DrawLine(&separator, at, strip.h / 2 - u(10), at, strip.h / 2 + u(10));
    bool freeze = view == View::ready ? frozenStart : scene.still != nullptr;
    bool pause = scene.paused;
    for (int j = 0; j < int(items.size()); ++j) {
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
            bool selected = rateChoice == config.fps;
            if (selected || hover == j) {
                gd::SolidBrush tile(selected ? gate::highlight : gate::buttonHover);
                rounded(g, tile, float(x), float(cy - u(11)), float(w), float(u(22)), gate::radius * scale);
            }
            type.draw(g, item.text, x, y, w, h, gate::body * scale, selected ? gate::signal : gate::ink, selected);
            continue;
        }
        bool active = (id == Cmd::color && paletteOpen) || (id == Cmd::microphone && config.mic) ||
                      (id == Cmd::systemSound && config.system) ||
                      (id == Cmd::point && scene.ink.active == Tool::pointer) ||
                      (id == Cmd::pen && scene.ink.active == Tool::pen) ||
                      (id == Cmd::arrow && scene.ink.active == Tool::arrow) ||
                      (id == Cmd::box && scene.ink.active == Tool::box) ||
                      (id == Cmd::marker && scene.ink.active == Tool::marker) ||
                      (id == Cmd::laser && scene.ink.active == Tool::laser) ||
                      (id == Cmd::lens && scene.ink.active == Tool::lens) || (id == Cmd::freeze && freeze) ||
                      (id == Cmd::includeBar && includeToolbar) || (id == Cmd::pause && pause);
        bool primary = (id == Cmd::record && wantVideo) || id == Cmd::stop || (id == Cmd::png && !subject);
        bool dim = disabled(id);
        const bool passive = id == Cmd::level && (view != View::ready || !target);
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
            if (includeToolbar)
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
            if (!config.mic)
                line(-8, -8, 8, 8);
            break;
        case Cmd::systemSound:
            line(-8, -3, -5, -3);
            line(-8, -3, -8, 3);
            line(-8, 3, -5, 3);
            line(-5, -3, -1, -7);
            line(-5, 3, -1, 7);
            line(-1, -7, -1, 7);
            if (config.system) {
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
            if (view == View::watching) {
                type.draw(g, L"旁拍", x, y, w, h - u(14), gate::body * scale, gate::signal, true);
                auto size = std::to_wstring(width(choice)) + L" × " + std::to_wstring(height(choice));
                type.draw(g, size, x, y + u(18), w, h - u(18), gate::fine * scale, gate::subtle);
            } else if (view == View::ready) {
                wstring info = std::to_wstring(width(choice)) + L" × " + std::to_wstring(height(choice));
                type.draw(g, info, x, y, w, h - u(14), gate::body * scale, gate::strong, true);
                type.draw(g, follow ? L"跟随窗口" : L"固定区域", x, y + u(18), w, h - u(18), gate::fine * scale,
                          gate::subtle);
            } else if (recorder) {
                if (subject) {
                    type.draw(g, L"旁录", x, y, u(36), h, gate::body * scale, gate::signal, true);
                    x += u(40);
                }
                auto& met = recorder->meter;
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
                if (config.mic || config.system) {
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
        case Cmd::arrow:
            line(-7, 7, 7, -7);
            line(-2, -7, 7, -7);
            line(7, -7, 7, 2);
            break;
        case Cmd::box:
            g.DrawRectangle(&p, cx - u(8), cy - u(6), u(16), u(12));
            break;
        case Cmd::marker:
            line(-5, 1, 4, -8);
            line(-5, 1, -1, 5);
            line(-1, 5, 8, -4);
            line(4, -8, 8, -4);
            line(-5, 2, -7, 5);
            line(-8, 8, 5, 8);
            break;
        case Cmd::laser:
            ring(4);
            line(0, -8, 0, -6);
            line(-8, 0, -6, 0);
            line(0, 6, 0, 8);
            line(6, 0, 8, 0);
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
        case Cmd::chooseColor: {
            const bool chosen = item.sample == swatch;
            const auto tone = palette[item.sample];
            gd::SolidBrush chip(gd::Color(tone | 0xff000000));
            rounded(g, chosen ? solid : muted, cx - 10 * scale, cy - 10 * scale, 20 * scale, 20 * scale, 5 * scale);
            rounded(g, chip, cx - 9 * scale, cy - 9 * scale, 18 * scale, 18 * scale, 4 * scale);
            if (chosen) {
                p.SetWidth(2 * scale);
                p.SetColor(gd::Color(item.sample == 6 ? gate::strong : gate::onSignal));
                line(-4, 0, -1, 3);
                line(-1, 3, 4, -3);
            }
            break;
        }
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
    if (auto area = noticeBounds(); width(area) > 0) {
        rounded(g, muted, float(area.left + u(4)), 5 * scale, float(width(area) - u(8)), float(strip.h - u(10)),
                gate::radius * scale);
        type.draw(g, wide(notice), area.left, 0, width(area), strip.h, gate::body * scale, gate::signalHover);
    }
    if (includeToolbar && view == View::recording) {
        g.Flush(gd::FlushIntentionSync);
        publishToolbar();
    }
    InvalidateRect(bar, nullptr, FALSE);
}
void Overlay::publishToolbar() {
    if (!includeToolbar || view != View::recording || !strip.dc)
        return;
    // Reuse the backing DIBs. The current scene and the encoder can each
    // retain one snapshot, so never repaint either of those two in place.
    auto slot = std::find_if(toolbarFrames.begin(), toolbarFrames.end(),
                             [](const auto& frame) { return frame.use_count() <= 1; });
    if (slot == toolbarFrames.end())
        return;
    auto& frame = *slot;
    if (!frame)
        frame = std::make_shared<ToolbarFrame>();
    frame->bounds = barRect;
    frame->selection = choice;
    frame->dpi = scale;
    frame->strip.copy(strip);
    if (tip.handle() && IsWindowVisible(tip.handle()) && GetWindowRect(tip.handle(), &frame->hintBounds))
        frame->hint.copy(tip.bitmap());
    else
        frame->hint.release();
    frame->pointer = {-1, -1};
    frame->pressed = false;
    POINT at = mouseScreen();
    if (config.cursor && PtInRect(&barRect, at)) {
        frame->pointer = {at.x - barRect.left, at.y - barRect.top};
        frame->pressed = down >= 0;
    }
    std::lock_guard guard(scene.lock);
    scene.toolbar = frame;
}
int Overlay::frameRate(Cmd cmd) {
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
bool Overlay::disabled(Cmd command) const {
    if (view == View::saving)
        return true;
    if (scene.paused && !(subject && command == Cmd::png) && command != Cmd::includeBar &&
        command != Cmd::pause && command != Cmd::stop &&
        command != Cmd::grip && command != Cmd::level)
        return true;
    return (command == Cmd::undo || command == Cmd::erase) && scene.ink.strokes.empty();
}
wstring Overlay::tooltip(const Item& item) const {
    const bool preparing = view == View::ready;
    auto keyed = [&](wstring text, int n) {
        auto key = bindings[n].caption();
        return key.empty() ? text : text + L"   " + key;
    };
    switch (item.id) {
    case Cmd::includeBar:
        return includeToolbar ? L"不录入工具栏" : L"录入工具栏";
    case Cmd::record: {
        wstring text = subject     ? L"开始旁录 · " + std::to_wstring(config.fps) + L" FPS"
                       : wantVideo ? L"开始录制"
                                   : L"录制截图讲解";
        text += config.mic ? (config.system ? L" · 麦克风和系统声音" : L" · 麦克风")
                           : (config.system ? L" · 仅系统声音" : L" · 静音");
        return wantVideo && !subject ? text + L"   Enter" : text;
    }
    case Cmd::freeze:
        if (preparing)
            return frozenStart ? L"从实时画面开始录制" : L"以冻结画面开始录制";
        return keyed(scene.still ? L"恢复实时画面" : L"冻结画面", 2);
    case Cmd::pause:
        if (subject)
            return scene.paused ? L"继续旁录" : L"暂停旁录";
        return keyed(scene.paused ? L"继续录制" : L"暂停录制", 3);
    case Cmd::level:
        if (view == View::watching)
            return L"只拍框内 · 可直接操作 CueFrame";
        if (preparing) {
            if (target)
                return follow ? L"切换为固定区域" : L"切换为跟随窗口";
            return item.tip;
        }
        if (scene.paused)
            return L"已暂停";
        if (config.mic && recorder && recorder->meter.silent)
            return L"麦克风暂时没有输入";
        return config.mic ? (config.system ? L"麦克风电平 · 系统声音已开启" : L"麦克风电平")
                          : (config.system ? L"仅录系统声音" : L"静音录制");
    case Cmd::color:
        if (!paletteOpen)
            return wstring(L"画笔颜色 · ") + paletteNames[swatch];
        break;
    default:
        break;
    }
    return item.tip;
}
int Overlay::hit(POINT p) {
    auto covered = noticeBounds();
    if (PtInRect(&covered, p))
        return -1;
    for (int i = 0; i < int(items.size()); ++i)
        if (PtInRect(&items[i].box, p) && !disabled(items[i].id))
            return i;
    return -1;
}
void Overlay::hint(int index) {
    if (bar)
        KillTimer(bar, hintTimer);
    if (index < 0 || index >= int(items.size())) {
        bool shown = tip.handle() && IsWindowVisible(tip.handle());
        tip.hide();
        if (shown)
            publishToolbar();
        return;
    }
    const auto& item = items[index];
    tip.show(tooltip(item), barRect, barRect.left + item.box.left + width(item.box) / 2);
    publishToolbar();
}
void Overlay::notify(string text) {
    hint(-1);
    hover = down = -1;
    dismissPalette();
    if (subject) {
        tip.show(wide(text), barRect, barRect.left + width(barRect) / 2);
        SetTimer(bar, hintTimer, 1800, nullptr);
        paintBar();
        return;
    }
    notice = std::move(text);
    noticeUntil = now() + second * 17 / 10;
    paintBar();
}

void Overlay::paintBoard() {
    if (view == View::selection || !rootWnd)
        return;
    Ink ink;
    std::shared_ptr<Surface> base;
    {
        std::lock_guard guard(scene.lock);
        ink = scene.ink;
        base = scene.still;
        if (!base && ink.active == Tool::lens)
            base = scene.latest;
    }
    const bool solid = view == View::ready || bool(scene.still);
    int w = width(choice), h = height(choice);
    layer.resize(w, h);
    if (solid && base) {
        layer.fit(*base);
        for (size_t i = 0; i < size_t(w) * h; ++i)
            layer.pixels[i] |= 0xff000000;
    } else {
        std::fill_n(layer.pixels, size_t(w) * h, ink.active != Tool::pointer ? 0x01000000u : 0u);
    }
    {
        gd::Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(layer.pixels));
        gd::Graphics g(&bmp);
        ink.paint(g, now(), false, true);
        gd::Color color(view == View::ready ? gate::signal
                        : scene.paused      ? gate::accent
                        : solid             ? gate::signalHover
                                            : translucent(gate::signal, 175));
        gd::Pen border(color, view == View::ready ? 2.5f * scale : 2.f * scale);
        g.DrawRectangle(&border, 0, 0, w - 1, h - 1);
        if (view == View::ready) {
            gd::SolidBrush handle(color);
            for (int x : {0, w / 2, w - 1})
                for (int y : {0, h / 2, h - 1})
                    if (x != w / 2 || y != h / 2)
                        g.FillRectangle(&handle, x - u(5), y - u(5), u(10), u(10));
        }
    }
    if (ink.active == Tool::lens && base && ink.mouse.x >= 0 && ink.mouse.y >= 0 && ink.mouse.x < w &&
        ink.mouse.y < h) {
        ink.loupe(layer.dc, *base, w, h);
        GdiFlush();
        int r = min(int(94 * ink.dpi), min(w, h) / 2);
        int cx = clamp<int>(ink.mouse.x, r, w - r), cy = clamp<int>(ink.mouse.y, r, h - r);
        for (int y = cy - r; y < cy + r; ++y)
            for (int x = cx - r; x < cx + r; ++x)
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) < r * r)
                    layer.pixels[y * w + x] |= 0xff000000;
    }
    if (view == View::ready) {
        RedrawWindow(rootWnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        return;
    }
    POINT originPx{choice.left, choice.top}, zero{};
    SIZE dim{w, h};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(rootWnd, nullptr, &originPx, &dim, layer.dc, &zero, 0, &blend, ULW_ALPHA))
        throw std::runtime_error("画布更新失败，请重新选择范围");
}
void Overlay::updateInput() {
    bool pass = view != View::ready && !scene.still && (scene.paused || scene.ink.active == Tool::pointer);
    auto style = GetWindowLongPtrW(rootWnd, GWL_EXSTYLE);
    auto next = pass ? style | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE : style & ~(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    if (style != next)
        SetWindowLongPtrW(rootWnd, GWL_EXSTYLE, next);
    if (!pass && view != View::saving)
        SetFocus(rootWnd);
}
void Overlay::changeTool(Tool t) {
    {
        std::lock_guard guard(scene.lock);
        scene.ink.end(now());
        scene.ink.active = t;
    }
    updateInput();
    paintBoard();
    paintBar();
}
void Overlay::cursorPos(POINT p) {
    std::lock_guard guard(scene.lock);
    scene.ink.move(p);
    scene.ink.clicked = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
}
void Overlay::hotkeys(bool on) {
    if (!rootWnd)
        return;
    if (subject) {
        if (!on && std::exchange(shotKey, false))
            UnregisterHotKey(rootWnd, shotId);
        return;
    }
    bool conflict = false;
    for (int i = 0; i < int(keys.size()); ++i) {
        if (keys[i])
            UnregisterHotKey(rootWnd, 70 + i);
        keys[i] = on && bindings[i + 2].bind(rootWnd, 70 + i);
        conflict |= on && bindings[i + 2].vk && !keys[i];
    }
    if (conflict)
        notify("部分快捷键已被占用，可使用工具条");
}
void Overlay::setPaused(bool pause) {
    if (pause)
        dismissPalette();
    std::lock_guard guard(scene.lock);
    Tick t = now();
    if (pause) {
        scene.ink.end(t);
        pausedAt = t;
    } else {
        for (auto& stroke : scene.ink.strokes)
            if (stroke.ended && pausedAt)
                stroke.ended += t - pausedAt;
        pausedAt = 0;
    }
    scene.paused = pause;
}
bool Overlay::nearTap(POINT p, POINT start) const {
    return abs(p.x - start.x) < max(2, GetSystemMetrics(SM_CXDRAG)) &&
           abs(p.y - start.y) < max(2, GetSystemMetrics(SM_CYDRAG));
}
void Overlay::commitTap() {
    auto click = std::exchange(tap, std::nullopt);
    if (click && click->due && click->mark && ready()) {
        scene.ink.begin(click->at, palette[swatch]);
        scene.ink.end(now());
        paintBar();
        paintBoard();
    }
}
void Overlay::dragTap() {
    auto click = std::exchange(tap, std::nullopt);
    if (click->mark)
        scene.ink.begin(click->at, palette[swatch]);
    else if (scene.ink.active == Tool::pointer) {
        edge = 16;
        was = choice;
    }
}
void Overlay::resumeDrag() {
    // Windows also sends DBLCLK for a click followed by a drag. Put back
    // the single mark and trace the drag from the second press.
    completingTap = false;
    commitTap();
    tap = Tap{origin, 0, scene.ink.active != Tool::pointer && scene.ink.active != Tool::lens};
    ClientToScreen(rootWnd, &origin);
    dragTap();
}
void Overlay::action(Cmd c, int sample) {
    commitTap();
    if (view == View::saving || view == View::selection || closing)
        return;
    if (disabled(c))
        return;
    hint(-1);
    if (c == Cmd::includeBar) {
        if (subject || (view != View::recording && !(ready() && wantVideo)))
            return;
        includeToolbar = !includeToolbar;
        if (!includeToolbar) {
            std::lock_guard guard(scene.lock);
            scene.toolbar.reset();
        }
        if (view == View::recording && !customBar)
            layout();
        else
            paintBar();
        return;
    }
    if (c == Cmd::color || c == Cmd::chooseColor) {
        if (c == Cmd::chooseColor) {
            if (!paletteOpen || sample < 0 || sample >= int(std::size(palette)))
                return;
            swatch = sample;
        }
        paletteOpen = !paletteOpen;
        layout();
        return;
    }
    dismissPalette();
    if (int fps = frameRate(c)) {
        if (view == View::ready && wantVideo) {
            config.fps = fps;
            paintBar();
        }
        return;
    }
    if (c == Cmd::microphone || c == Cmd::systemSound) {
        if ((view == View::ready || view == View::watching) && wantVideo) {
            bool& enabled = c == Cmd::microphone ? config.mic : config.system;
            enabled = !enabled;
            layout();
        }
        return;
    }
    Tick t = now();
    switch (c) {
    case Cmd::level:
        if (view == View::ready && target) {
            follow = !follow;
            scene.window = follow ? target : nullptr;
        }
        break;
    case Cmd::point:
        changeTool(Tool::pointer);
        return;
    case Cmd::pen:
        changeTool(Tool::pen);
        return;
    case Cmd::box:
        changeTool(Tool::box);
        return;
    case Cmd::arrow:
        changeTool(Tool::arrow);
        return;
    case Cmd::marker:
        changeTool(Tool::marker);
        return;
    case Cmd::laser:
        changeTool(Tool::laser);
        return;
    case Cmd::lens:
        changeTool(Tool::lens);
        return;
    case Cmd::undo:
    case Cmd::erase: {
        std::lock_guard guard(scene.lock);
        scene.ink.end(t);
        if (c == Cmd::erase)
            scene.ink.strokes.clear();
        else if (!scene.ink.strokes.empty())
            scene.ink.strokes.pop_back();
        break;
    }
    case Cmd::freeze: {
        if (view == View::ready) {
            frozenStart = !frozenStart;
            break;
        }
        std::lock_guard guard(scene.lock);
        if (scene.still)
            scene.still.reset();
        else if (scene.latest)
            scene.still = scene.latest;
        else
            return;
        break;
    }
    case Cmd::pause: {
        if (!recorder || !recorder->meter.ready)
            return;
        if (scene.paused && scene.window && !scene.still) {
            RECT q{};
            if (!windowBox(scene.window, q) || !MonitorFromRect(&q, MONITOR_DEFAULTTONULL)) {
                notify("请先还原目标窗口");
                return;
            }
        }
        setPaused(!scene.paused);
        break;
    }
    case Cmd::stop:
        requestClose();
        return;
    case Cmd::close:
        finish({});
        return;
    case Cmd::reselect:
        selectAgain();
        return;
    case Cmd::png: {
        if (subject) {
            snapshot();
            return;
        }
        if (view != View::ready || !scene.still)
            return;
        Surface result;
        compose(result, *scene.still, scene.ink, t, false);
        auto path = clipName(false);
        result.png(path);
        finish({path, {}, {{"w", result.w}, {"h", result.h}}});
        return;
    }
    case Cmd::record: {
        if (view != View::ready && view != View::watching)
            return;
        auto output = clipName(true);
        if (!frozenStart) {
            scene.still.reset();
            scene.ink.active = Tool::pointer;
        }
        shade.reset();
        auto controls = surfaces();
        std::copy(controls.begin(), controls.end(), scene.controls.begin());
        ShowWindow(rootWnd, SW_HIDE);
        SetWindowLongPtrW(rootWnd, GWL_EXSTYLE, GetWindowLongPtrW(rootWnd, GWL_EXSTYLE) | WS_EX_LAYERED);
        view = View::recording;
        recorder = std::make_unique<Recorder>();
        layout();
        updateInput();
        paintBoard();
        place(rootWnd, choice);
        DwmFlush();
        recorder->start(scene, config, output);
        hotkeys(true);
        return;
    }
    default:
        return;
    }
    updateInput();
    paintBoard();
    paintBar();
}
void Overlay::track() {
    ++ticks;
    if (closing || parkedSelection)
        return;
    if (!completingTap && tap && tap->due && now() >= tap->due)
        commitTap();
    if (view == View::selection) {
        if (visibleBoard) {
            visibleBoard = false;
            drawSelection();
        }
        return;
    }
    if (subject && ticks % 5 == 0)
        raiseObserver();
    if (view == View::watching)
        return;
    if (recorder && recorder->meter.finished) {
        recorder->join();
        auto& r = recorder->report;
        if (subject && !r.frames && view != View::saving) {
            string problem = r.error;
            recorder.reset();
            view = View::watching;
            scene.paused = false;
            scene.latest.reset();
            layout();
            notify(problem);
            return;
        }
        if (!r.frames && view != View::saving && sheet.dc) {
            string problem = r.error;
            hotkeys(false);
            recorder.reset();
            ShowWindow(rootWnd, SW_HIDE);
            SetWindowLongPtrW(rootWnd, GWL_EXSTYLE, WS_EX_TOPMOST | WS_EX_TOOLWINDOW);
            view = View::ready;
            scene.paused = false;
            scene.still = std::make_shared<Surface>();
            scene.still->crop(sheet, local(choice, world));
            scene.latest.reset();
            shade.showBehind(rootWnd, world);
            place(rootWnd, choice);
            layout();
            updateInput();
            paintBoard();
            notice = problem;
            noticeUntil = now() + second * 4;
            paintBar();
            return;
        }
        finish({r.file, r.error, r.describe()});
        return;
    }
    if (view == View::saving)
        return;
    if (recorder && recorder->meter.ready)
        sheet.release();
    if (recorder && recorder->meter.windowLost.exchange(false)) {
        {
            std::lock_guard guard(scene.lock);
            scene.still = scene.latest;
        }
        notify("目标窗口不可用，保持冻结");
        paintBoard();
        updateInput();
    }
    if (scene.paused) {
        if (!pausedAt) {
            setPaused(true);
            updateInput();
            paintBoard();
        }
        if (ticks % 4 == 0)
            paintBar();
        return;
    }
    if (scene.window && view == View::recording && !scene.still) {
        RECT r{};
        if (windowBox(scene.window, r) && MonitorFromRect(&r, MONITOR_DEFAULTTONULL) && !EqualRect(&r, &choice)) {
            {
                std::lock_guard guard(scene.lock);
                if (width(r) != width(choice) || height(r) != height(choice))
                    for (auto& s : scene.ink.strokes)
                        for (auto& p : s.points) {
                            p.x = MulDiv(p.x, width(r), width(choice));
                            p.y = MulDiv(p.y, height(r), height(choice));
                        }
                scene.area = choice = r;
            }
            paintBoard();
            if (!customBar)
                layout();
        }
    }
    auto point = mouseScreen();
    bool moved = point.x != mouse.x || point.y != mouse.y;
    mouse = point;
    if (!scene.ink.pressing && (PtInRect(&barRect, point) || !PtInRect(&choice, point))) {
        cursorPos({-1, -1});
    } else if (!scene.ink.pressing)
        cursorPos({point.x - choice.left, point.y - choice.top});
    bool repaint = scene.ink.active == Tool::lens && (moved || view == View::recording);
    {
        std::lock_guard guard(scene.lock);
        if (ticks % 3 == 0 && std::any_of(scene.ink.strokes.begin(), scene.ink.strokes.end(),
                                          [](const Stroke& s) { return s.tool == Tool::laser && s.ended; })) {
            scene.ink.prune(now());
            repaint = true;
        }
    }
    if (repaint)
        paintBoard();
    if (ticks % 4 == 0)
        paintBar();
    else if (includeToolbar && moved && PtInRect(&barRect, point))
        publishToolbar();
}
void Overlay::pauseForLock() {
    if (view != View::recording || !recorder || scene.paused)
        return;
    // Don't start a microphone behind the lock screen while an encoder
    // is still being initialized. Only the user can resume an active take.
    if (!recorder->meter.ready)
        requestClose();
    else
        action(Cmd::pause);
}
void Overlay::requestClose() {
    if (recorder) {
        if (view != View::saving) {
            view = View::saving;
            hotkeys(false);
            recorder->stop();
            paintBar();
            ShowWindow(rootWnd, SW_HIDE);
        }
    } else
        finish({});
}
void Overlay::finish(Result r) {
    if (closing)
        return;
    closing = true;
    shade.reset();
    hotkeys(false);
    if (rootWnd)
        KillTimer(rootWnd, timerId);
    tip.reset();
    if (bar)
        DestroyWindow(bar);
    bar = nullptr;
    if (rootWnd)
        DestroyWindow(rootWnd);
    rootWnd = nullptr;
    if (done)
        done(std::move(r));
}
void Overlay::handleKey(int key) {
    const bool dismissHint = key == VK_ESCAPE && tip.handle() && IsWindowVisible(tip.handle());
    hint(-1);
    if (dismissHint)
        return;
    if (key == VK_ESCAPE) {
        if (dismissPalette())
            return;
        if (view == View::recording) {
            if (!scene.paused)
                changeTool(Tool::pointer);
            return;
        }
        requestClose();
        return;
    }
    if (view == View::selection) {
        if (key == VK_SPACE) {
            MONITORINFO i{sizeof(i)};
            GetMonitorInfoW(MonitorFromPoint(mouse, MONITOR_DEFAULTTONEAREST), &i);
            target = nullptr;
            choice = intersect(world, i.rcMonitor);
            confirm();
        } else if (key == VK_RETURN)
            confirm();
        return;
    }
    if (key == 'Z' && (GetKeyState(VK_CONTROL) & 0x8000)) {
        action(Cmd::undo);
        return;
    }
    if (view == View::ready) {
        if (key == VK_RETURN) {
            action(wantVideo ? Cmd::record : Cmd::png);
            return;
        }
        if (key >= VK_LEFT && key <= VK_DOWN) {
            RECT r = choice;
            int dx = (key == VK_RIGHT) - (key == VK_LEFT), dy = (key == VK_DOWN) - (key == VK_UP);
            if (GetKeyState(VK_SHIFT) & 0x8000) {
                r.right += dx;
                r.bottom += dy;
            } else
                OffsetRect(&r, dx, dy);
            adjust(r);
        }
    }
}
LRESULT CALLBACK Overlay::dispatch(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR) reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
    auto* self = reinterpret_cast<Overlay*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!self || self->closing)
        return DefWindowProcW(h, msg, wp, lp);
    try {
        return self->handle(h, msg, wp, lp);
    } catch (const std::exception& e) {
        if (self->recorder) {
            self->requestClose();
            self->notice = e.what();
        } else
            self->finish({{}, e.what()});
        return 0;
    }
}
LRESULT Overlay::handle(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (parkedSelection) {
        if (msg == WM_CLOSE || msg == WM_DISPLAYCHANGE)
            return 0;
        if (msg != WM_PAINT)
            return DefWindowProcW(h, msg, wp, lp);
    }
    bool tools = h == bar;
    POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    // A remote pointer may already have moved again by the time the button
    // message is dispatched. Commit the position carried by the event.
    auto eventScreen = [&] {
        POINT at = p;
        return ClientToScreen(h, &at) ? at : mouseScreen();
    };
    switch (msg) {
    case WM_CLOSE:
        requestClose();
        return 0;
    case WM_DISPLAYCHANGE:
        requestClose();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SETCURSOR: {
        POINT q = mouseScreen();
        ScreenToClient(h, &q);
        LPCWSTR id = IDC_CROSS;
        if (tools) {
            const int at = hit(q);
            const bool info = at >= 0 && items[at].id == Cmd::level && (view != View::ready || !target);
            id = at < 0 || info ? IDC_ARROW : at == 0 ? IDC_SIZEALL : IDC_HAND;
        } else if (view != View::selection) {
            switch (handleAt(q)) {
            case 1:
            case 2:
                id = IDC_SIZEWE;
                break;
            case 4:
            case 8:
                id = IDC_SIZENS;
                break;
            case 5:
            case 10:
                id = IDC_SIZENWSE;
                break;
            case 6:
            case 9:
                id = IDC_SIZENESW;
                break;
            default:
                id = scene.ink.active == Tool::pointer ? (view == View::ready ? IDC_SIZEALL : IDC_ARROW) : IDC_CROSS;
            }
        }
        SetCursor(LoadCursorW(nullptr, id));
        return TRUE;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        auto& s = tools ? strip : view == View::ready ? layer : selection;
        if (s.dc)
            BitBlt(dc, 0, 0, s.w, s.h, s.dc, 0, 0, SRCCOPY);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wp == timerId)
            track();
        else if (tools && wp == hintTimer)
            hint(hover);
        return 0;
    case WM_HOTKEY:
        if (subject) {
            if (shotKey && wp == shotId && LOWORD(lp) == shotBinding.flags && HIWORD(lp) == shotBinding.vk)
                snapshot();
            return 0;
        }
        if (wp >= 70 && wp <= 72)
            action(wp == 70 ? Cmd::freeze : wp == 71 ? Cmd::pause : Cmd::stop);
        if (wp == 73)
            action(scene.ink.active == Tool::pen ? Cmd::point : Cmd::pen);
        return 0;
    case WM_KEYDOWN:
        if (subject && !selecting())
            return 0;
        commitTap();
        if (wp != VK_ESCAPE || !(lp & (1LL << 30)))
            handleKey(int(wp));
        return 0;
    case WM_RBUTTONUP:
        commitTap();
        if (view == View::saving || dismissPalette() || tools)
            return 0;
        if (view == View::selection)
            requestClose();
        else if (view == View::ready && scene.ink.strokes.empty())
            selectAgain();
        else if (!scene.paused)
            changeTool(Tool::pointer);
        return 0;
    case WM_CAPTURECHANGED:
        completingTap = false;
        return 0;
    case WM_LBUTTONDBLCLK:
        if (!tools && ready() && tap && tap->due && !paletteOpen && !handleAt(p)) {
            completingTap = true;
            origin = p;
            SetCapture(h);
            return 0;
        }
        [[fallthrough]];
    case WM_LBUTTONDOWN: {
        commitTap();
        if (view == View::saving || (!tools && scene.paused))
            return 0;
        const auto covered = noticeBounds();
        if ((tools && PtInRect(&covered, p)) || (view == View::ready && width(covered) > 0)) {
            down = -1;
            noticeUntil = 0;
            paintBar();
            return 0;
        }
        SetCapture(h);
        if (tools) {
            down = hit(p);
            paintBar();
            grip = p;
            hint(-1);
            return 0;
        }
        if (view == View::selection) {
            drag = true;
            origin = eventScreen();
            return 0;
        }
        if (dismissPalette()) {
            ReleaseCapture();
            return 0;
        }
        edge = handleAt(p);
        if (!edge && ready()) {
            origin = eventScreen();
            tap = Tap{p, 0, scene.ink.active != Tool::pointer && scene.ink.active != Tool::lens};
            return 0;
        }
        if (edge) {
            origin = eventScreen();
            was = choice;
            return 0;
        }
        {
            std::lock_guard guard(scene.lock);
            scene.ink.begin(p, palette[swatch]);
        }
        paintBoard();
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (tools) {
            if (down == 0 && GetCapture() == bar) {
                POINT q = eventScreen();
                auto wa = workArea(rect(q.x, q.y, 1, 1));
                int w = width(barRect), ht = height(barRect);
                barRect = rect(clamp<int>(q.x - grip.x, wa.left, max<LONG>(wa.left, wa.right - w)),
                               clamp<int>(q.y - grip.y, wa.top, max<LONG>(wa.top, wa.bottom - ht)), w, ht);
                customBar = true;
                place(bar, barRect);
                publishToolbar();
                return 0;
            }
            int i = hit(p);
            if (i != hover) {
                hover = i;
                paintBar();
                hint(-1);
                if (i >= 0 && down < 0)
                    SetTimer(bar, hintTimer, gate::tipDelay, nullptr);
                TRACKMOUSEEVENT tr{sizeof(tr), TME_LEAVE, h};
                TrackMouseEvent(&tr);
            }
            return 0;
        }
        if (view == View::selection) {
            POINT q = eventScreen();
            if (q.x != mouse.x || q.y != mouse.y) {
                choose(q);
                visibleBoard = true;
            }
            return 0;
        }
        if (completingTap) {
            if (nearTap(p, origin))
                return 0;
            resumeDrag();
        }
        if (tap && !tap->due) {
            if (nearTap(p, tap->at))
                return 0;
            dragTap();
        }
        if (edge) {
            POINT q = eventScreen();
            int dx = q.x - origin.x, dy = q.y - origin.y;
            RECT r = was;
            if (edge & 1)
                r.left += dx;
            if (edge & 2)
                r.right += dx;
            if (edge & 4)
                r.top += dy;
            if (edge & 8)
                r.bottom += dy;
            if (edge & 16)
                OffsetRect(&r, dx, dy);
            adjust(r);
            return 0;
        }
        if (scene.paused)
            return 0;
        cursorPos(p);
        if (scene.ink.pressing || scene.ink.active == Tool::lens)
            paintBoard();
        return 0;
    }
    case WM_MOUSELEAVE:
        if (tools) {
            hover = -1;
            hint(-1);
            paintBar();
        }
        return 0;
    case WM_LBUTTONUP: {
        const bool complete = std::exchange(completingTap, false);
        if (GetCapture() == h)
            ReleaseCapture();
        if (complete) {
            // Wait for the second release so it cannot fall through to the
            // underlying application or become a click in the new recording.
            if (!ready())
                return 0;
            if (nearTap(p, origin) && !handleAt(p)) {
                tap.reset();
                action(wantVideo ? Cmd::record : Cmd::png);
                return 0;
            }
            resumeDrag();
        }
        if (tools) {
            int wasDown = std::exchange(down, -1);
            if (wasDown > 0 && wasDown == hit(p))
                action(items[wasDown].id, items[wasDown].sample);
            return 0;
        }
        if (view == View::selection) {
            POINT q = eventScreen();
            if (abs(q.x - origin.x) < u(4) && abs(q.y - origin.y) < u(4))
                drag = false;
            const bool snapped = !drag;
            choose(q);
            confirm();
            if (snapped && ready())
                tap = Tap{{}, now() + Tick(GetDoubleClickTime()) * second / 1000};
            return 0;
        }
        if (tap && !tap->due) {
            if (nearTap(p, tap->at)) {
                tap->due = now() + Tick(GetDoubleClickTime()) * second / 1000;
                return 0;
            }
            dragTap();
        }
        if (scene.paused)
            return 0;
        if (edge) {
            edge = 0;
            return 0;
        }
        {
            std::lock_guard guard(scene.lock);
            scene.ink.move(p);
            scene.ink.end(now());
        }
        paintBar();
        paintBoard();
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}
} // namespace cf

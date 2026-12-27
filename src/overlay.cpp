#include "overlay.h"
#include "window_capture.h"
#include "gate_tokens.h"
#include "region_capture.h"
namespace cf {
namespace gd = Gdiplus;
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
// Moving a window can synchronously request pixels at the new position.
// Prepare the backing image first and never let Windows copy the old client bits.
static void positionCanvas(HWND wnd, RECT r) {
    if (!SetWindowPos(wnd, nullptr, r.left, r.top, width(r), height(r),
                      SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS))
        throw std::runtime_error("无法更新选区位置");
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
    for (auto hand : hands)
        if (hand) {
            if (GetCursor() == hand)
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            DestroyCursor(hand);
        }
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
    if (!subject) {
        properties = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName,
                                     L"CueFrame · 画笔属性", WS_POPUP, 0, 0, 1, 1, bar, nullptr, wc.hInstance, this);
        if (!properties)
            throw std::runtime_error("无法创建画笔属性面板");
        scene.ink.brush.gestures = readJson(data() / L"brush.json")["gestures"] == true;
    }
    tip.attach(bar);
    toolbar.scale = GetDpiForWindow(rootWnd) / 96.f;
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
        place(bar, toolbar.barRect);
    }
}
void Overlay::raiseObserver() {
    // A new full-screen picker must not bury the only stop button. Leave
    // unrelated applications, menus, pointer capture and keyboard focus alone.
    if (!IsWindowVisible(bar) || toolbar.items.empty())
        return;
    RECT other{}, overlap{};
    if (!toolbar.customBar && subjectBar && IsWindowVisible(subjectBar) && GetWindowRect(subjectBar, &other) &&
        IntersectRect(&overlap, &toolbar.barRect, &other)) {
        const auto bounds = workArea(toolbar.barRect);
        const int h = height(toolbar.barRect), gap = u(gate::gap);
        int top = other.top - h - gap;
        if (top < bounds.top)
            top = other.bottom + gap;
        if (top >= bounds.top && top + h <= bounds.bottom) {
            hint(-1);
            OffsetRect(&toolbar.barRect, 0, top - toolbar.barRect.top);
            place(bar, toolbar.barRect);
        }
    }
    POINT at{toolbar.barRect.right - width(toolbar.items.back().box) / 2 - u(gate::space), toolbar.barRect.top + height(toolbar.barRect) / 2};
    HWND top = WindowFromPoint(at);
    DWORD pid{};
    if (top && top != bar && top != tip.handle() && GetWindowThreadProcessId(top, &pid) &&
        pid == GetCurrentProcessId())
        place(bar, toolbar.barRect);
}
void Overlay::watch() {
    // Only the initial picker freezes the desktop. From now on the original
    // CueFrame remains interactive, even under the outline of the watched area.
    view = View::watching;
    target = nullptr;
    scene.area = choice;
    scene.ink.dpi = toolbar.scale;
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
void Overlay::drawBackdrop(RECT area, RECT dirty, RECT keep) {
    selection.resize(sheet.w, sheet.h);
    if (!shadePixel.dc) {
        shadePixel.resize(1, 1);
        shadePixel.pixels[0] = SelectionShade::color;
    }
    const int saved = SaveDC(selection.dc);
    if (!IsRectEmpty(&keep))
        ExcludeClipRect(selection.dc, keep.left, keep.top, keep.right, keep.bottom);
    BitBlt(selection.dc, dirty.left, dirty.top, width(dirty), height(dirty), sheet.dc, dirty.left, dirty.top, SRCCOPY);
    ExcludeClipRect(selection.dc, area.left, area.top, area.right, area.bottom);
    BLENDFUNCTION alpha{AC_SRC_OVER, 0, SelectionShade::opacity, 0};
    AlphaBlend(selection.dc, dirty.left, dirty.top, width(dirty), height(dirty), shadePixel.dc, 0, 0, 1, 1, alpha);
    RestoreDC(selection.dc, saved);
}
void Overlay::drawSelection() {
    auto r = local(choice, world);
    int x = clamp(int(mouse.x - world.left), 0, sheet.w - 1), y = clamp(int(mouse.y - world.top), 0, sheet.h - 1);
    drawBackdrop(r, local(world, world));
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
        gd::Pen border(gd::Color(gate::signal), gate::wire * toolbar.scale);
        g.DrawRectangle(&border, int(r.left) + 1, int(r.top) + 1, max(0, width(r) - 2), max(0, height(r) - 2));

        rounded(g, dark, float(px), float(py), float(box), float(panel), gate::panelRadius * toolbar.scale);
        uint32_t rgb = sheet.pixels[y * sheet.w + x] & 0xffffff;
        wchar_t code[32];
        swprintf_s(code, L"#%06X", rgb);
        gd::SolidBrush dot{gd::Color(rgb | 0xff000000)};
        g.FillEllipse(&dot, px + u(39), py + size + u(41), u(11), u(11));
        type.draw(g, code, px + u(58), py + size + u(33), u(86), u(24), gate::body * toolbar.scale, gate::ink, false, false,
                  L"Consolas");
        type.draw(g, std::to_wstring(width(r)) + L" × " + std::to_wstring(height(r)), px, py + size + u(10), box,
                  u(24), gate::title * toolbar.scale, gate::strong, true);
    }
    int left = px + u(6), top = py + u(6);
    SetStretchBltMode(selection.dc, COLORONCOLOR);
    StretchBlt(selection.dc, left, top, size, size, sheet.dc, x - 7, y - 7, 15, 15, SRCCOPY);
    {
        gd::Graphics g(selection.dc);
        gd::Pen pen(gd::Color(gate::signal), gate::wire * toolbar.scale);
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
    scene.ink.dpi = toolbar.scale;
    scene.ink.active = Tool::pointer;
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
    finishDrag();
    commitTap();
    completingTap = false;
    parkedSelection = true;
    dismissProperty();
    shade.reset();
    hint(-1);
    if (GetCapture() == rootWnd || GetCapture() == bar)
        ReleaseCapture();
    scene.ink.end(now());
    toolbar.down = toolbar.hover = -1;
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
    toolbar.customBar = false;
    layout();
    SetForegroundWindow(rootWnd);
    SetFocus(rootWnd);
}
void Overlay::revealTools() {
    if (!bar || !recorder || closing)
        return;
    // Keep the captured area, tool, pause state and clock unchanged.
    dismissProperty();
    auto pt = mouseScreen();
    auto wa = workArea(rect(pt.x, pt.y, 1, 1));
    const int w = width(toolbar.barRect), h = height(toolbar.barRect);
    const int x = clamp<int>(pt.x - w / 2, wa.left, max<LONG>(wa.left, wa.right - w));
    const int y = clamp<int>(pt.y + u(18), wa.top, max<LONG>(wa.top, wa.bottom - h));
    toolbar.barRect = rect(x, y, w, h);
    toolbar.customBar = true;
    hint(-1);
    place(bar, toolbar.barRect);
    paintBar();
}
void Overlay::selectAgain() {
    tap.reset();
    completingTap = false;
    edge = 0;
    dismissProperty();
    shade.reset();
    hint(-1);
    ShowWindow(bar, SW_HIDE);
    ShowWindow(rootWnd, SW_HIDE);
    SetWindowLongPtrW(rootWnd, GWL_EXSTYLE, WS_EX_TOPMOST | WS_EX_TOOLWINDOW);
    view = View::selection;
    const auto brush = scene.ink.brush;
    scene.ink = Ink{};
    scene.ink.brush = brush;
    scene.still.reset();
    toolbar.customBar = false;
    choose(mouseScreen());
    drawSelection();
    place(rootWnd, world);
    SetForegroundWindow(rootWnd);
    SetFocus(rootWnd);
}
void Overlay::adjust(RECT r) {
    if ((!adjusting && EqualRect(&choice, &r)) || r.left < world.left || r.right > world.right ||
        r.top < world.top || r.bottom > world.bottom || width(r) < 8 || height(r) < 8)
        return;
    adjusting = barPending = false;
    selection.release();
    scene.ink.transform([&](POINT& p) {
        p.x += scene.area.left - r.left;
        p.y += scene.area.top - r.top;
    });
    scene.area = choice = r;
    target = nullptr;
    follow = false;
    scene.window = nullptr;
    scene.still->crop(sheet, local(choice, world));
    paintBoard(true);
    layout();
}
void Overlay::finishDrag() {
    edge = 0;
    if (adjusting)
        adjust(choice);
}
void Overlay::dragArea(POINT screen, bool final) {
    if (!ready())
        return;
    RECT r = was;
    const auto dx = screen.x - origin.x, dy = screen.y - origin.y;
    if (edge == moveArea) {
        // A full-width selection can still slide vertically, and vice versa.
        OffsetRect(&r, clamp(dx, world.left - was.left, world.right - was.right),
                   clamp(dy, world.top - was.top, world.bottom - was.bottom));
    } else {
        if (edge & 1)
            r.left = clamp(was.left + dx, world.left, was.right - 8);
        if (edge & 2)
            r.right = clamp(was.right + dx, was.left + 8, world.right);
        if (edge & 4)
            r.top = clamp(was.top + dy, world.top, was.bottom - 8);
        if (edge & 8)
            r.bottom = clamp(was.bottom + dy, was.top + 8, world.bottom);
    }
    if (final) {
        edge = 0;
        adjust(r);
    } else if (!EqualRect(&choice, &r)) {
        auto previous = std::exchange(choice, r);
        previewArea(previous);
    }
}
// During a drag the HWND and its backing DIB stay in desktop coordinates.
// Only the border and tint move. Keep the crop and ink history intact until release.
void Overlay::previewArea(RECT previous) {
    const bool first = !adjusting;
    const auto r = local(choice, world);
    RECT dirty = local(world, world), keep{};
    if (!first) {
        auto old = local(previous, world);
        UnionRect(&dirty, &old, &r);
        if (scene.ink.strokes.empty()) {
            keep = intersect(r, old);
            InflateRect(&keep, -u(9), -u(9));
        }
    }
    drawBackdrop(r, dirty, keep);
    {
        gd::Graphics g(selection.dc);
        g.TranslateTransform(float(r.left), float(r.top));
        g.SetClip(gd::Rect(0, 0, width(r), height(r)));
        auto state = g.Save();
        g.TranslateTransform(float(scene.area.left - choice.left), float(scene.area.top - choice.top));
        scene.ink.paint(g, now(), false, true);
        g.Restore(state);
        drawHandles(g);
    }
    if (first) {
        adjusting = true;
        positionCanvas(rootWnd, world);
    }
    // Add only the changed bands. Never validate the center here, since it
    // may also have been exposed by the toolbar moving away.
    if (IsRectEmpty(&keep))
        InvalidateRect(rootWnd, &dirty, FALSE);
    else {
        for (RECT band : {RECT{dirty.left, dirty.top, dirty.right, keep.top},
                          RECT{dirty.left, keep.bottom, dirty.right, dirty.bottom},
                          RECT{dirty.left, keep.top, keep.left, keep.bottom},
                          RECT{keep.right, keep.top, dirty.right, keep.bottom}})
            InvalidateRect(rootWnd, &band, FALSE);
    }
    UpdateWindow(rootWnd);
    barPending = true;
}
int Overlay::handleAt(POINT p) {
    if (view != View::ready)
        return 0;
    // Reserve an interior grip even on an 8 px selection or at high DPI.
    const int bx = min<int>(u(8), width(choice) / 4), by = min<int>(u(8), height(choice) / 4);
    int hit = 0;
    if (p.x < bx)
        hit |= 1;
    else if (p.x >= width(choice) - bx)
        hit |= 2;
    if (p.y < by)
        hit |= 4;
    else if (p.y >= height(choice) - by)
        hit |= 8;
    return hit;
}

bool Overlay::dismissProperty() {
    if (!toolbar.panel)
        return false;
    hint(-1);
    toolbar.hideProperty();
    ShowWindow(properties, SW_HIDE);
    paintBar();
    return true;
}

void Overlay::editBrush(int x) {
    {
        std::lock_guard guard(scene.lock);
        toolbar.adjustBrush(scene.ink.brush, x);
    }
    paintBar();
}

RECT Overlay::noticeBounds() const {
    return toolbar.noticeBounds(model());
}

ToolbarModel Overlay::model() const {
    ToolbarModel model;
    model.mode = view;
    model.observer = subject != nullptr;
    model.video = wantVideo;
    model.shotKey = shotKey;
    model.target = !adjusting && target != nullptr;
    model.follow = !adjusting && follow;
    model.includeBar = includeToolbar;
    model.frozenStart = frozenStart;
    model.paused = scene.paused;
    model.still = scene.still != nullptr;
    model.hasInk = !scene.ink.strokes.empty();
    model.canUndo = scene.ink.canUndo();
    model.canRedo = scene.ink.canRedo();
    model.brush = scene.ink.brush;
    model.active = scene.ink.active;
    model.selectionWidth = width(choice);
    model.selectionHeight = height(choice);
    if (recorder) {
        model.meter.present = true;
        model.meter.ready = recorder->meter.ready.load();
        model.meter.silent = recorder->meter.silent.load();
        model.meter.elapsed = recorder->meter.elapsed.load();
        model.meter.level = recorder->meter.level.load();
    }
    model.mic = config.mic;
    model.system = config.system;
    model.fps = config.fps;
    model.bindings = bindings;
    return model;
}

SIZE Overlay::fitTools(int available, float factor) {
    return toolbar.fit(model(), available, factor);
}

void Overlay::layout() {
    if (toolbar.panel) {
        toolbar.hideProperty();
        ShowWindow(properties, SW_HIDE);
    }
    hint(-1);
    toolbar.resetInteraction();
    const auto work = workArea(choice);
    toolbar.arrange(model(), choice, work, GetDpiForWindow(rootWnd) / 96.f);
    paintBar();
    const int w = toolbar.strip.w, h = toolbar.strip.h;
    SetWindowRgn(bar, CreateRoundRectRgn(0, 0, w + 1, h + 1, u(4 * gate::radius), u(4 * gate::radius)), TRUE);
    place(bar, toolbar.barRect);
    UpdateWindow(bar);
}

void Overlay::paintBar() {
    if (!toolbar.strip.dc)
        return;
    auto state = model();
    if (toolbar.panel) {
        toolbar.paintProperty(state.brush, type);
        InvalidateRect(properties, nullptr, FALSE);
    }
    if (toolbar.paint(state, type))
        publishToolbar();
    InvalidateRect(bar, nullptr, FALSE);
}
void Overlay::publishToolbar() {
    if (!includeToolbar || view != View::recording || !toolbar.strip.dc)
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
    frame->bounds = toolbar.barRect;
    frame->selection = choice;
    frame->dpi = toolbar.scale;
    frame->strip.copy(toolbar.strip);
    frame->popupBounds = toolbar.popupRect;
    if (toolbar.panel)
        frame->popup.copy(toolbar.popup);
    else
        frame->popup.release();
    if (tip.handle() && IsWindowVisible(tip.handle()) && GetWindowRect(tip.handle(), &frame->hintBounds))
        frame->hint.copy(tip.bitmap());
    else
        frame->hint.release();
    frame->pointer = {-1, -1};
    frame->pressed = false;
    POINT at = mouseScreen();
    frame->overPopup = config.cursor && PtInRect(&toolbar.popupRect, at);
    if (frame->overPopup || (config.cursor && PtInRect(&toolbar.barRect, at))) {
        const auto area = frame->overPopup ? toolbar.popupRect : toolbar.barRect;
        frame->pointer = {at.x - area.left, at.y - area.top};
        frame->pressed = toolbar.down >= 0;
    }
    std::lock_guard guard(scene.lock);
    scene.toolbar = frame;
}
int Overlay::frameRate(Cmd command) {
    return Toolbar::frameRate(command);
}
bool Overlay::disabled(Cmd command) const {
    return toolbar.disabled(model(), command);
}
wstring Overlay::tooltip(const Item& item) const {
    return toolbar.tooltip(model(), item);
}
int Overlay::hit(POINT p) {
    return toolbar.hit(model(), p);
}
void Overlay::hint(int index) {
    if (bar)
        KillTimer(bar, hintTimer);
    if (index < 0 || index >= int(toolbar.items.size())) {
        bool shown = tip.handle() && IsWindowVisible(tip.handle());
        tip.hide();
        if (shown)
            publishToolbar();
        return;
    }
    const auto& item = toolbar.items[index];
    if (item.id == Cmd::slider)
        return;
    RECT avoid = toolbar.barRect;
    if (toolbar.panel)
        UnionRect(&avoid, &toolbar.barRect, &toolbar.popupRect);
    tip.show(tooltip(item), avoid, toolbar.barRect.left + item.box.left + width(item.box) / 2);
    publishToolbar();
}
void Overlay::notify(string text) {
    hint(-1);
    toolbar.hover = toolbar.down = -1;
    dismissProperty();
    if (subject) {
        tip.show(wide(text), toolbar.barRect, toolbar.barRect.left + width(toolbar.barRect) / 2);
        SetTimer(bar, hintTimer, 1800, nullptr);
        paintBar();
        return;
    }
    toolbar.notice = std::move(text);
    toolbar.noticeUntil = now() + second * 17 / 10;
    paintBar();
}

void Overlay::drawHandles(gd::Graphics& g) const {
    const int w = width(choice), h = height(choice);
    g.SetSmoothingMode(gd::SmoothingModeAntiAlias);
    gd::Pen border(gd::Color(gate::signal), 2.5f * toolbar.scale);
    g.DrawRectangle(&border, 0, 0, w - 1, h - 1);
    gd::SolidBrush handle{gd::Color(gate::signal)};
    for (int x : {0, w / 2, w - 1})
        for (int y : {0, h / 2, h - 1})
            if (x != w / 2 || y != h / 2)
                g.FillRectangle(&handle, x - u(5), y - u(5), u(10), u(10));
}
void Overlay::paintBoard(bool position) {
    if (view == View::selection || !rootWnd)
        return;
    Ink ink;
    std::shared_ptr<Surface> base;
    {
        std::lock_guard guard(scene.lock);
        ink = scene.ink.snapshot();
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
        ink.paint(g, pausedAt ? pausedAt : now(), false, true);
        if (ready())
            drawHandles(g);
        else {
            gd::Color color(scene.paused ? gate::accent : solid ? gate::signalHover : translucent(gate::signal, 175));
            gd::Pen border(color, 2.f * toolbar.scale);
            g.DrawRectangle(&border, 0, 0, w - 1, h - 1);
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
        if (position)
            positionCanvas(rootWnd, choice);
        RedrawWindow(rootWnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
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
        dismissProperty();
    std::lock_guard guard(scene.lock);
    Tick t = now();
    if (pause) {
        scene.ink.end(t);
        pausedAt = t;
    } else {
        if (pausedAt)
            scene.ink.delay(t - pausedAt);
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
        scene.ink.begin(click->at, toolbar.palette[toolbar.swatch]);
        scene.ink.end(now());
        paintBar();
        paintBoard();
    }
}
void Overlay::dragTap() {
    auto click = std::exchange(tap, std::nullopt);
    if (click->mark)
        scene.ink.begin(click->at, toolbar.palette[toolbar.swatch]);
    else if (scene.ink.active == Tool::pointer) {
        edge = moveArea;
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
    if (adjusting)
        finishDrag();
    commitTap();
    if (view == View::saving || view == View::selection || closing)
        return;
    if (disabled(c))
        return;
    hint(-1);
    if (toolbar.isProperty(c)) {
        if (subject || toolbar.panel == c) {
            dismissProperty();
            return;
        }
        toolbar.resetInteraction();
        toolbar.showProperty(c, workArea(toolbar.barRect));
        if (toolbar.panel) {
            paintBar();
            SetWindowRgn(properties, CreateRoundRectRgn(0, 0, toolbar.popup.w + 1, toolbar.popup.h + 1,
                                                       u(2 * gate::panelRadius), u(2 * gate::panelRadius)), TRUE);
            place(properties, toolbar.popupRect);
            UpdateWindow(properties);
        }
        return;
    }
    if (c == Cmd::chooseColor) {
        if (toolbar.panel == Cmd::color && sample >= 0 && sample < int(std::size(Toolbar::palette)))
            toolbar.swatch = sample;
        dismissProperty();
        return;
    }
    dismissProperty();
    if (c == Cmd::includeBar) {
        if (subject || (view != View::recording && !(ready() && wantVideo)))
            return;
        includeToolbar = !includeToolbar;
        if (!includeToolbar) {
            std::lock_guard guard(scene.lock);
            scene.toolbar.reset();
        }
        if (view == View::recording && !toolbar.customBar)
            layout();
        else
            paintBar();
        return;
    }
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
    case Cmd::gesture: {
        bool enabled;
        {
            std::lock_guard guard(scene.lock);
            scene.ink.end(t);
            enabled = scene.ink.brush.gestures = !scene.ink.brush.gestures;
        }
        changeTool(Tool::pen);
        try {
            writeFile(data() / L"brush.json", json{{"gestures", enabled}}.dump());
        } catch (const std::exception&) {
            notify("本次已切换，未能记住手势设置");
        }
        return;
    }
    case Cmd::lens:
        changeTool(Tool::lens);
        return;
    case Cmd::undo:
    case Cmd::redo:
    case Cmd::erase: {
        std::lock_guard guard(scene.lock);
        scene.ink.end(t);
        scene.ink.prune(t);
        if (c == Cmd::erase)
            scene.ink.clear();
        else if (c == Cmd::redo)
            scene.ink.redo();
        else
            scene.ink.undo();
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
        scene.controls.back() = properties;
        ShowWindow(rootWnd, SW_HIDE);
        SetWindowLongPtrW(rootWnd, GWL_EXSTYLE, GetWindowLongPtrW(rootWnd, GWL_EXSTYLE) | WS_EX_LAYERED);
        view = View::recording;
        layout();
        updateInput();
        paintBoard();
        place(rootWnd, choice);
        DwmFlush();
        auto next = std::make_unique<Recorder>();
        next->start(sceneOwner, config, output);
        recorder = std::move(next);
        recordingDeadline = now() + 8 * second;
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
    if (adjusting) {
        if (std::exchange(barPending, false))
            layout();
        return;
    }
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
            toolbar.notice = problem;
            toolbar.noticeUntil = now() + second * 4;
            paintBar();
            return;
        }
        finish({r.file, r.error, r.describe()});
        return;
    }
    // This timer runs on the UI thread, independently of media and driver
    // calls. No recording in progress is timed out once its first frame lands.
    if (recorder && recordingDeadline && (view == View::saving || !recorder->meter.ready) &&
        now() >= recordingDeadline && recorder->retire()) {
        const bool savedFrames = recorder->meter.ready;
        finish({{}, savedFrames ? "保存超时，若成功可在本地素材中查看" : "录制未启动，请重试"});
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
                    scene.ink.transform([&](POINT& p) {
                        p.x = MulDiv(p.x, width(r), width(choice));
                        p.y = MulDiv(p.y, height(r), height(choice));
                    });
                scene.area = choice = r;
            }
            paintBoard();
            if (!toolbar.customBar)
                layout();
        }
    }
    auto point = mouseScreen();
    bool moved = point.x != mouse.x || point.y != mouse.y;
    mouse = point;
    const bool overTools = PtInRect(&toolbar.barRect, point) || PtInRect(&toolbar.popupRect, point);
    if (!scene.ink.pressing && (overTools || !PtInRect(&choice, point))) {
        cursorPos({-1, -1});
    } else if (!scene.ink.pressing)
        cursorPos({point.x - choice.left, point.y - choice.top});
    bool repaint = scene.ink.active == Tool::lens && (moved || view == View::recording);
    {
        std::lock_guard guard(scene.lock);
        if (ticks % 3 == 0)
            repaint |= scene.ink.prune(now());
    }
    if (repaint)
        paintBoard();
    if (ticks % 4 == 0)
        paintBar();
    else if (includeToolbar && moved && overTools)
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
            dismissProperty();
            view = View::saving;
            hotkeys(false);
            recordingDeadline = now() + (recorder->meter.ready ? 8 * second : second / 2);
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
    if (key == VK_ESCAPE && dismissProperty())
        return;
    if (dismissHint)
        return;
    if (key == VK_ESCAPE) {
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
    if ((key == 'Z' || key == 'Y') && (GetKeyState(VK_CONTROL) & 0x8000)) {
        action(key == 'Y' ? Cmd::redo : Cmd::undo);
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
            self->toolbar.notice = e.what();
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
    const bool panelWindow = h == properties;
    const bool tools = h == bar || panelWindow;
    POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (panelWindow) {
        p.x += toolbar.popupRect.left - toolbar.barRect.left;
        p.y += toolbar.popupRect.top - toolbar.barRect.top;
    }
    // A remote pointer may already have moved again by the time the button
    // message is dispatched. Commit the position carried by the event.
    auto eventScreen = [&] {
        POINT at = p;
        return ClientToScreen(tools ? bar : h, &at) ? at : mouseScreen();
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
        ScreenToClient(tools ? bar : h, &q);
        if (tools) {
            const int at = hit(q);
            const bool info = at >= 0 && toolbar.items[at].id == Cmd::level && (view != View::ready || !target);
            SetCursor(LoadCursorW(nullptr, at < 0 || info ? IDC_ARROW : at == 0 ? IDC_SIZEALL : IDC_HAND));
        } else
            SetCursor(canvasCursor(q));
        return TRUE;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        auto& s = panelWindow ? toolbar.popup : tools ? toolbar.strip : ready() && !adjusting ? layer : selection;
        if (s.dc)
            BitBlt(dc, 0, 0, s.w, s.h, s.dc, 0, 0, SRCCOPY);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_TIMER:
        if (wp == timerId)
            track();
        else if (tools && wp == hintTimer)
            hint(toolbar.hover);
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
        if (adjusting && wp >= VK_LEFT && wp <= VK_DOWN)
            finishDrag();
        commitTap();
        if (wp != VK_ESCAPE || !(lp & (1LL << 30)))
            handleKey(int(wp));
        return 0;
    case WM_RBUTTONUP:
        if (adjusting)
            finishDrag();
        commitTap();
        if (view == View::saving || dismissProperty() || tools)
            return 0;
        if (view == View::selection)
            requestClose();
        else if (view == View::ready && scene.ink.strokes.empty())
            selectAgain();
        else if (!scene.paused)
            changeTool(Tool::pointer);
        return 0;
    case WM_CAPTURECHANGED:
        if (!tools && ready()) {
            completingTap = false;
            finishDrag();
            if (tap && !tap->due)
                tap.reset();
        }
        return 0;
    case WM_LBUTTONDBLCLK:
        if (!tools && ready() && tap && tap->due && !toolbar.panel && !handleAt(p)) {
            completingTap = true;
            origin = p;
            SetCapture(h);
            if (scene.ink.active == Tool::pointer)
                SetCursor(gripCursor(true));
            return 0;
        }
        [[fallthrough]];
    case WM_LBUTTONDOWN: {
        commitTap();
        if (view == View::saving || (!tools && scene.paused))
            return 0;
        const auto covered = noticeBounds();
        if ((tools && PtInRect(&covered, p)) || (view == View::ready && width(covered) > 0)) {
            toolbar.down = -1;
            toolbar.noticeUntil = 0;
            paintBar();
            return 0;
        }
        SetCapture(h);
        if (tools) {
            if (h == bar && hit(p) == 0)
                dismissProperty();
            toolbar.down = hit(p);
            grip = p;
            hint(-1);
            if (toolbar.down >= 0 && toolbar.items[toolbar.down].id == Cmd::slider)
                editBrush(p.x);
            else
                paintBar();
            return 0;
        }
        if (view == View::selection) {
            drag = true;
            origin = eventScreen();
            return 0;
        }
        if (dismissProperty()) {
            ReleaseCapture();
            return 0;
        }
        edge = handleAt(p);
        if (!edge && ready()) {
            origin = eventScreen();
            tap = Tap{p, 0, scene.ink.active != Tool::pointer && scene.ink.active != Tool::lens};
            if (scene.ink.active == Tool::pointer)
                SetCursor(gripCursor(true));
            return 0;
        }
        if (edge) {
            origin = eventScreen();
            was = choice;
            return 0;
        }
        {
            std::lock_guard guard(scene.lock);
            scene.ink.begin(p, toolbar.palette[toolbar.swatch]);
        }
        paintBoard();
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (tools) {
            if (panelWindow && GetCapture() == properties && toolbar.down >= 0 &&
                toolbar.items[toolbar.down].id == Cmd::slider) {
                editBrush(p.x);
                return 0;
            }
            if (toolbar.down == 0 && GetCapture() == bar) {
                POINT q = eventScreen();
                auto wa = workArea(rect(q.x, q.y, 1, 1));
                int w = width(toolbar.barRect), ht = height(toolbar.barRect);
                toolbar.barRect = rect(clamp<int>(q.x - grip.x, wa.left, max<LONG>(wa.left, wa.right - w)),
                               clamp<int>(q.y - grip.y, wa.top, max<LONG>(wa.top, wa.bottom - ht)), w, ht);
                toolbar.customBar = true;
                place(bar, toolbar.barRect);
                publishToolbar();
                return 0;
            }
            int i = hit(p);
            if (i != toolbar.hover) {
                toolbar.hover = i;
                paintBar();
                hint(-1);
                if (i >= 0 && toolbar.down < 0)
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
            dragArea(eventScreen());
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
            toolbar.hover = -1;
            hint(-1);
            paintBar();
        }
        return 0;
    case WM_LBUTTONUP: {
        auto release = [&] {
            if (GetCapture() == h)
                ReleaseCapture();
        };
        if (!tools && ready()) {
            // Finish before ReleaseCapture synchronously clears the drag state.
            if (std::exchange(completingTap, false)) {
                if (nearTap(p, origin) && !handleAt(p)) {
                    tap.reset();
                    release();
                    action(wantVideo ? Cmd::record : Cmd::png);
                    return 0;
                }
                resumeDrag();
            }
            if (tap && !tap->due) {
                if (nearTap(p, tap->at)) {
                    tap->due = now() + Tick(GetDoubleClickTime()) * second / 1000;
                    release();
                    SetCursor(canvasCursor(p));
                    return 0;
                }
                dragTap();
            }
            if (edge) {
                // A fast or remote drag can arrive with no intermediate mouse move.
                auto at = eventScreen();
                dragArea(at, true);
                release();
                ScreenToClient(rootWnd, &at);
                SetCursor(canvasCursor(at));
                return 0;
            }
        }
        release();
        if (tools) {
            int wasDown = std::exchange(toolbar.down, -1);
            if (wasDown > 0 && toolbar.items[wasDown].id == Cmd::slider) {
                editBrush(p.x);
                dismissProperty();
            } else if (wasDown > 0 && wasDown == hit(p)) {
                action(toolbar.items[wasDown].id, toolbar.items[wasDown].sample);
            } else {
                paintBar();
            }
            return 0;
        }
        if (view == View::selection) {
            // Right-click can return to the picker while a previous drag is
            // still held. Its release is not a fresh click to snap a window.
            if (!drag)
                return 0;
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
        if (scene.paused)
            return 0;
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

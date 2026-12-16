#pragma once
#include "capture_type.h"
#include "keys.h"
#include "surface.h"
namespace cf {
enum class ToolbarCommand {
    grip,
    level,
    point,
    pen,
    gesture,
    lens,
    color,
    chooseColor,
    thickness,
    opacity,
    duration,
    slider,
    redo,
    undo,
    erase,
    includeBar,
    freeze,
    pause,
    stop,
    record,
    png,
    close,
    reselect,
    microphone,
    systemSound,
    fps15,
    fps30,
    fps45,
    fps60
};
enum class ToolbarMode { selection, ready, watching, recording, saving };
struct ToolbarItem {
    ToolbarCommand id;
    RECT box;
    wstring tip;
    wstring text;
    int sample = -1;
};
struct ToolbarMeter {
    bool present = false, ready = false, silent = false;
    Tick elapsed = 0;
    float level = 0;
};
// Everything the toolbar needs from the capture session for one layout or paint pass.
// Timing, encoding and ink capture stay outside this interface.
struct ToolbarModel {
    ToolbarMode mode = ToolbarMode::selection;
    bool observer = false, video = true, shotKey = false, target = false, follow = false;
    bool includeBar = false, frozenStart = false, paused = false, still = false;
    bool hasInk = false, canUndo = false, canRedo = false;
    BrushSettings brush;
    Tool active = Tool::pointer;
    int selectionWidth = 0, selectionHeight = 0;
    ToolbarMeter meter;
    bool mic = true, system = false;
    int fps = 30;
    Bindings bindings{};
    bool ready() const { return mode == ToolbarMode::ready; }
    bool watching() const { return mode == ToolbarMode::watching; }
    bool recording() const { return mode == ToolbarMode::recording; }
    bool saving() const { return mode == ToolbarMode::saving; }
};
// Owns both native toolbar variants: button list, fitting, painting, palette,
// hit testing, disabled state and tooltip text. Recording code never reads these.
class Toolbar {
  public:
    using Cmd = ToolbarCommand;
    using Item = ToolbarItem;
    inline static constexpr uint32_t palette[] = {0xff573e, 0xffcb49, 0x3dd7aa, 0x549bff, 0xd988ff, 0xffffff, 0x171a22};
    inline static constexpr const wchar_t* paletteNames[] = {L"珊瑚红", L"金黄", L"薄荷绿", L"天蓝", L"紫色", L"白色", L"黑色"};
    static int frameRate(Cmd command);
    static void handPath(Gdiplus::GraphicsPath& path, bool closed);
    int u(float v) const { return int(std::round(v * scale)); }
    SIZE measure(const ToolbarModel& model, float factor);
    SIZE fit(const ToolbarModel& model, int available, float factor);
    void arrange(const ToolbarModel& model, RECT choice, RECT work, float dpi);
    bool paint(const ToolbarModel& model, const CaptureType& type);
    bool disabled(const ToolbarModel& model, Cmd command) const;
    wstring tooltip(const ToolbarModel& model, const Item& item) const;
    int hit(const ToolbarModel& model, POINT p) const;
    RECT noticeBounds(const ToolbarModel& model) const;
    bool isProperty(Cmd c) const;
    void showProperty(Cmd c, RECT work);
    void hideProperty();
    void adjustBrush(BrushSettings& brush, int x) const;
    void paintProperty(const BrushSettings& brush, const CaptureType& type);
    std::optional<Cmd> panel;
    Surface popup;
    RECT popupRect{};
    size_t mainCount = 0;
    void resetInteraction() { hover = down = -1; }
    float scale = 1;
    Surface strip;
    vector<Item> items;
    vector<int> dividers;
    RECT barRect{};
    bool customBar = false;
    int hover = -1, down = -1, swatch = 0;
    string notice;
    Tick noticeUntil = 0;
    friend struct Harness;
};
static_assert(std::size(Toolbar::palette) == std::size(Toolbar::paletteNames));
} // namespace cf

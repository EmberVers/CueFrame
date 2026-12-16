#pragma once
#include "common.h"
namespace cf {
// A top-down BGRA DIB. GDI and GDI+ use the same coordinates as the desktop.
struct Surface {
    int w = 0, h = 0;
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ old = nullptr;
    uint32_t* pixels = nullptr;
    Surface() = default;
    Surface(int x, int y) { resize(x, y); }
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
    void release();
    void resize(int x, int y);
    void copy(const Surface& other);
    void fit(const Surface& other);
    void crop(const Surface& src, RECT region);
    void grab(RECT screen);
    void png(const fs::path& file) const;
    ~Surface() { release(); }
};
enum class Tool { pointer, pen, line, arrow, box, ellipse, lens };
struct BrushSettings {
    bool gestures = false;
    int width = 4, opacity = 100, seconds = 0;
};
struct Stroke {
    Tool tool = Tool::pen;
    uint32_t color = 0xff604a;
    float size = 4;
    vector<POINT> points;
    Tick ended = 0;
    int opacity = 100, seconds = 0;
    Tick expiry() const { return ended && seconds ? ended + seconds * second : 0; }
};
// Empty when the original trace should be kept.
std::optional<Stroke> recognize(const Stroke& trace, float dpi);
struct Ink {
    vector<Stroke> strokes;
    BrushSettings brush;
    POINT mouse{-1, -1};
    Tool active = Tool::pointer;
    bool pressing = false, clicked = false;
    float dpi = 1;
    void begin(POINT p, uint32_t color);
    void move(POINT p);
    void end(Tick t);
    bool prune(Tick t);
    void undo();
    void redo();
    void clear();
    bool canUndo() const { return !past.empty() || pressing; }
    bool canRedo() const { return !future.empty(); }
    void delay(Tick delta);
    void transform(const std::function<void(POINT&)>& adjust);
    Ink snapshot() const;
    void paint(Gdiplus::Graphics& g, Tick t, bool pointer, bool overlay = false) const;
    void loupe(HDC dc, const Surface& source, int w, int h) const;

  private:
    enum class Edit { add, shape, clear };
    struct Step {
        Edit edit;
        Tick expires;
        vector<Stroke> saved;
    };
    std::deque<Step> past, future;
    bool timed = false;
    void remember(Step step);
    void each(const std::function<void(Stroke&)>& visit);
};
void rounded(Gdiplus::Graphics& g, Gdiplus::Brush& brush, float x, float y, float w, float h, float r);
void textRun(Gdiplus::Graphics& g, std::wstring_view text, int x, int y, int w, int h, uint32_t color, bool center,
             const Gdiplus::Font& f);
void label(Gdiplus::Graphics& g, std::wstring_view text, int x, int y, int w, int h, float size,
           uint32_t color = 0xffffffff, bool bold = false, bool center = true,
           const wchar_t* font = L"Microsoft YaHei UI");
void compose(Surface& canvas, const Surface& frame, const Ink& ink, Tick at, bool cursor);
} // namespace cf

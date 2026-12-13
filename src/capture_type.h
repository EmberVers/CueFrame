#pragma once
#include "common.h"
namespace cf {
// The studio lazily owns one private collection for all its pickers. Keep its
// unpacked bytes alive until the last picker closes, before GDI+ shuts down.
class CaptureType {
    struct Face {
        vector<BYTE> data;
        Gdiplus::PrivateFontCollection collection;
        std::unique_ptr<Gdiplus::FontFamily> family;
        int style = Gdiplus::FontStyleRegular;
    };
    std::array<Face, 4> faces{};
    std::atomic<bool> ready = false;
    std::jthread loader;
    void load(std::stop_token stop);

  public:
    CaptureType();
    void wait();
    int loaded() const;
    void draw(Gdiplus::Graphics& g, std::wstring_view text, int x, int y, int w, int h, float size, uint32_t color,
              bool bold = false, bool center = true, const wchar_t* overrideFont = nullptr) const;
};
} // namespace cf

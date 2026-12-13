#include "capture_type.h"
#include "surface.h"
#include <dwrite_3.h>

namespace cf {
namespace gd = Gdiplus;
CaptureType::CaptureType() {
    if (fs::exists(root() / L"ui/fonts/index.css"))
        loader = std::jthread([this](std::stop_token stop) {
            try {
                load(stop);
            } catch (...) { /* Missing/unsupported fonts use the OS face. */
            }
        });
}
void CaptureType::wait() {
    if (loader.joinable())
        loader.join();
}
int CaptureType::loaded() const {
    if (!ready)
        return 0;
    return int(std::count_if(faces.begin(), faces.end(), [](auto& f) { return bool(f.family); }));
}
void CaptureType::load(std::stop_token stop) {
    auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct Uninit {
        bool initialized;
        ~Uninit() {
            if (initialized)
                CoUninitialize();
        }
    } lifetime{SUCCEEDED(hr)};
    ComPtr<IDWriteFactory5> factory;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5),
                                   reinterpret_cast<IUnknown**>(factory.GetAddressOf()))))
        return;
    constexpr const wchar_t* files[]{L"Gilroy-Light.woff2", L"Gilroy-ExtraBold.woff2", L"MiSans-Regular.woff2",
                                     L"MiSans-Semibold.woff2"};
    for (size_t i = 0; i < faces.size() && !stop.stop_requested(); ++i) {
        string data = readFile(root() / L"ui/fonts" / files[i], 8 * 1024 * 1024);
        ComPtr<IDWriteFontFileStream> stream;
        if (data.empty() ||
            FAILED(factory->UnpackFontFile(DWRITE_CONTAINER_TYPE_WOFF2, data.data(), UINT32(data.size()), &stream)))
            continue;
        UINT64 size{};
        if (FAILED(stream->GetFileSize(&size)) || !size || size > 32 * 1024 * 1024)
            continue;
        auto& face = faces[i];
        face.data.resize(size_t(size));
        const void* bytes = nullptr;
        void* context = nullptr;
        if (FAILED(stream->ReadFileFragment(&bytes, 0, size, &context)))
            continue;
        memcpy(face.data.data(), bytes, size_t(size));
        stream->ReleaseFileFragment(context);
        if (face.collection.AddMemoryFont(face.data.data(), int(size)) != gd::Ok)
            continue;
        auto family = std::make_unique<gd::FontFamily>();
        int found = 0;
        if (face.collection.GetFamilies(1, family.get(), &found) != gd::Ok || !found)
            continue;
        if (!family->IsStyleAvailable(gd::FontStyleRegular))
            face.style = gd::FontStyleBold;
        if (family->IsStyleAvailable(face.style))
            face.family = std::move(family);
    }
    ready = true;
}
void CaptureType::draw(gd::Graphics& g, std::wstring_view text, int x, int y, int w, int h, float size,
                       uint32_t color, bool bold, bool center, const wchar_t* overrideFont) const {
    if (!overrideFont && ready) {
        bool numeric = std::all_of(text.begin(), text.end(), [](wchar_t c) { return c < 128 || c == L'×'; });
        const auto& face = faces[(numeric ? 0 : 2) + (bold ? 1 : 0)];
        if (face.family) {
            gd::Font font(face.family.get(), size, face.style, gd::UnitPixel);
            if (font.GetLastStatus() == gd::Ok) {
                textRun(g, text, x, y, w, h, color, center, font);
                return;
            }
        }
    }
    label(g, text, x, y, w, h, size, color, bold, center, overrideFont ? overrideFont : L"Microsoft YaHei UI");
}
} // namespace cf

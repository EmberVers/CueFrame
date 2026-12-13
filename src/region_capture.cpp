#include "region_capture.h"
#include <magnification.h>

namespace cf {
namespace {
constexpr char unavailable[] = "当前系统无法单独采集区域。请重选并单击窗口，使用跟随窗口录制。";

// This system component isn't required by the app, PNG or window capture.
struct Magnifier {
    HMODULE library = LoadLibraryExW(L"Magnification.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    template <class Proc> Proc load(const char* name) const {
        auto address = library ? GetProcAddress(library, name) : nullptr;
        Proc proc{};
        static_assert(sizeof(proc) == sizeof(address));
        memcpy(&proc, &address, sizeof(proc));
        return proc;
    }
    decltype(&MagInitialize) init = load<decltype(&MagInitialize)>("MagInitialize");
    decltype(&MagUninitialize) uninit = load<decltype(&MagUninitialize)>("MagUninitialize");
    decltype(&MagSetWindowFilterList) filter = load<decltype(&MagSetWindowFilterList)>("MagSetWindowFilterList");
    decltype(&MagSetWindowSource) source = load<decltype(&MagSetWindowSource)>("MagSetWindowSource");
    decltype(&MagSetImageScalingCallback) receive =
        load<decltype(&MagSetImageScalingCallback)>("MagSetImageScalingCallback");
    bool active = init && uninit && filter && source && receive && init();
    ~Magnifier() {
        if (active)
            uninit();
        if (library)
            FreeLibrary(library);
    }
};
} // namespace
struct RegionCapture::Impl {
    Magnifier api;
    HWND host = nullptr, sampler = nullptr;
    RECT area{};
    Surface* target = nullptr;
    bool received = false;
    static inline thread_local Impl* reading = nullptr;

    static BOOL CALLBACK copyFrame(HWND, void* data, MAGIMAGEHEADER header, void*, MAGIMAGEHEADER, RECT, RECT, HRGN) {
        auto* self = reading;
        // The callback can identify an internal renderer window, not the
        // magnifier control. Bind the copy to this single synchronous call.
        if (!self || !data || !self->target)
            return FALSE;
        auto& output = *self->target;
        size_t bytes = size_t(output.w) * sizeof(uint32_t);
        if (header.width != UINT(output.w) || header.height != UINT(output.h) || header.stride < bytes ||
            size_t(header.offset) + size_t(header.stride) * (output.h - 1) + bytes > header.cbSize)
            return FALSE;
        auto* src = static_cast<const BYTE*>(data) + header.offset;
        if (header.stride == bytes)
            memcpy(output.pixels, src, bytes * output.h);
        else
            for (int y = 0; y < output.h; ++y)
                memcpy(output.pixels + size_t(output.w) * y, src + size_t(header.stride) * y, bytes);
        self->received = true;
        return TRUE;
    }
    void open(RECT bounds, std::span<const HWND> controls) {
        if (!api.active || width(bounds) < 1 || height(bounds) < 1)
            throw std::runtime_error(unavailable);
        area = bounds;
        vector<HWND> windows;
        for (auto h : controls) {
            if (!h)
                continue;
            DWORD pid{};
            GetWindowThreadProcessId(h, &pid);
            if (pid != GetCurrentProcessId())
                throw std::runtime_error(unavailable);
            windows.push_back(h);
        }
        if (windows.empty())
            throw std::runtime_error(unavailable);
        auto module = GetModuleHandleW(nullptr);
        host = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, L"STATIC", L"", WS_POPUP, 0, 0,
                               width(bounds), height(bounds), nullptr, nullptr, module, nullptr);
        if (!host)
            throw std::runtime_error(unavailable);
        sampler = CreateWindowExW(0, WC_MAGNIFIER, L"", WS_CHILD | WS_VISIBLE, 0, 0, width(bounds), height(bounds),
                                  host, nullptr, module, nullptr);
        if (!sampler || !api.receive(sampler, copyFrame) ||
            !api.filter(sampler, MW_FILTERMODE_EXCLUDE, int(windows.size()), windows.data()))
            throw std::runtime_error(unavailable);
    }
    void read(Surface& output) {
        output.resize(width(area), height(area));
        GdiFlush();
        received = false;
        target = &output;
        reading = this;
        const bool ok = api.source(sampler, area);
        reading = nullptr;
        target = nullptr;
        // Accept only a synchronous, complete image for this request. A
        // successful API return alone is not proof of a valid filtered frame.
        if (!ok || !received)
            throw std::runtime_error(unavailable);
    }
    ~Impl() {
        if (host)
            DestroyWindow(host);
    }
};
RegionCapture::RegionCapture(RECT area, std::span<const HWND> controls) : impl(std::make_unique<Impl>()) {
    impl->open(area, controls);
}
RegionCapture::~RegionCapture() = default;
void RegionCapture::read(Surface& target) {
    impl->read(target);
}
} // namespace cf

#include "region_capture.h"
#include <magnification.h>
#include <condition_variable>
#include <future>
#include <roapi.h>

namespace cf {
namespace {
constexpr char unavailable[] = "当前系统无法单独采集区域。请重选并单击窗口，使用跟随窗口录制。";

// The Windows callback must be installed on the thread that initialized
// the magnifier. Both feeds keep separate filters, clocks and encoders.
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
class SamplerThread {
    using Job = std::packaged_task<void(Magnifier&)>;
    std::mutex lock;
    std::condition_variable wake;
    std::deque<Job> jobs;
    bool closing = false;
    void run() {
        Magnifier api;
        for (;;) {
            std::unique_lock guard(lock);
            wake.wait(guard, [&] { return closing || !jobs.empty(); });
            if (jobs.empty())
                break;
            auto job = std::move(jobs.front());
            jobs.pop_front();
            guard.unlock();
            job(api);
        }
    }
    std::thread worker{[this] {
        auto hr = RoInitialize(RO_INIT_MULTITHREADED);
        run();
        if (SUCCEEDED(hr))
            RoUninitialize();
    }};

  public:
    ~SamplerThread() {
        {
            std::lock_guard guard(lock);
            closing = true;
        }
        wake.notify_one();
        worker.join();
    }
    template <class F> void sync(F task) {
        Job job(std::move(task));
        auto done = job.get_future();
        {
            std::lock_guard guard(lock);
            jobs.push_back(std::move(job));
        }
        wake.notify_one();
        done.get();
    }
};
// Keep the sampler alive only during capture. Joining a process-lifetime
// thread after Windows has already begun tearing down COM can deadlock.
std::mutex sessions;
std::optional<SamplerThread> worker;
size_t clients = 0;
} // namespace
struct RegionCapture::Impl {
    Magnifier& api;
    explicit Impl(Magnifier& api) : api(api) {}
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
        if (!api.active)
            throw std::runtime_error("无法初始化区域采集");
        if (width(bounds) < 1 || height(bounds) < 1)
            throw std::runtime_error(unavailable);
        area = bounds;
        vector<HWND> windows;
        for (auto h : controls) {
            if (!h)
                continue;
            DWORD pid{};
            GetWindowThreadProcessId(h, &pid);
            // The optional observer may have closed while the primary encoder was starting.
            if (!pid && !IsWindow(h))
                continue;
            if (pid != GetCurrentProcessId())
                throw std::runtime_error("录制工具已关闭，请重选区域");
            windows.push_back(h);
        }
        if (windows.empty())
            throw std::runtime_error(unavailable);
        auto module = GetModuleHandleW(nullptr);
        host = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, L"STATIC", L"", WS_POPUP, 0, 0,
                               width(bounds), height(bounds), nullptr, nullptr, module, nullptr);
        if (!host)
            throw std::runtime_error("无法创建区域采集窗口");
        sampler = CreateWindowExW(0, WC_MAGNIFIER, L"", WS_CHILD | WS_VISIBLE, 0, 0, width(bounds), height(bounds),
                                  host, nullptr, module, nullptr);
        if (!sampler)
            throw std::runtime_error("无法创建区域采集器 " + std::to_string(GetLastError()));
        if (!api.receive(sampler, copyFrame))
            throw std::runtime_error("无法接收区域画面");
        if (!api.filter(sampler, MW_FILTERMODE_EXCLUDE, int(windows.size()), windows.data()))
            throw std::runtime_error("无法过滤录制工具");
    }
    void read(Surface& output) {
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
RegionCapture::RegionCapture(RECT area, std::span<const HWND> controls) {
    std::lock_guard guard(sessions);
    if (!clients)
        worker.emplace();
    try {
        worker->sync([&](Magnifier& api) {
            auto local = std::make_unique<Impl>(api);
            local->open(area, controls);
            impl = std::move(local);
        });
        ++clients;
    } catch (...) {
        if (!clients)
            worker.reset();
        throw;
    }
}
RegionCapture::~RegionCapture() {
    std::lock_guard guard(sessions);
    worker->sync([&](Magnifier&) { impl.reset(); });
    if (!--clients)
        worker.reset();
}
void RegionCapture::read(Surface& target) {
    // The caller owns the DIB and may keep it beyond the sampler lifetime.
    target.resize(width(impl->area), height(impl->area));
    GdiFlush();
    worker->sync([&](Magnifier&) { impl->read(target); });
}
} // namespace cf

#include "window_capture.h"
#include <d3d11.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

namespace cf {
namespace cap = winrt::Windows::Graphics::Capture;
namespace dx = winrt::Windows::Graphics::DirectX;
using winrt::Windows::Graphics::SizeInt32;
static constexpr auto format = dx::DirectXPixelFormat::B8G8R8A8UIntNormalized;
bool windowBox(HWND hwnd, RECT& r) {
    if (!IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd))
        return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
        return false;
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) && !GetWindowRect(hwnd, &r))
        return false;
    return width(r) > 0 && height(r) > 0;
}
struct WindowCapture::Impl {
    cap::GraphicsCaptureItem target{nullptr};
    cap::Direct3D11CaptureFramePool pool{nullptr};
    cap::GraphicsCaptureSession session{nullptr};
    dx::Direct3D11::IDirect3DDevice device{nullptr};
    SizeInt32 size{};
    ComPtr<ID3D11Device> gpu;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> staging;
    string phase;
    void start(HWND hwnd) {
        phase = "Windows 录制支持";
        if (!cap::GraphicsCaptureSession::IsSupported())
            throw std::runtime_error("此设备无法跟随窗口，可改为框选固定区域");
        if (!gpu) {
            HRESULT hr =
                D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                  nullptr, 0, D3D11_SDK_VERSION, &gpu, nullptr, &context);
            if (FAILED(hr))
                check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                        nullptr, 0, D3D11_SDK_VERSION, &gpu, nullptr, &context),
                      "显卡无法启动窗口采集");
        }
        auto interop = winrt::get_activation_factory<cap::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        // Windows 10 may run a completion callback after the last free-threaded pool closes.
        // Keep the already loaded Windows capture module alive for this process only.
        static const bool keepModule = [] {
            HMODULE module{};
            return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"GraphicsCapture.dll", &module) != 0;
        }();
        (void)keepModule;
        // After a restore Windows can report a valid client area before the
        // compositor accepts the HWND again. Retry only this transient resume error.
        const auto deadline = GetTickCount64() + 160;
        HRESULT opened;
        for (;;) {
            opened = interop->CreateForWindow(hwnd, winrt::guid_of<cap::GraphicsCaptureItem>(),
                                              winrt::put_abi(target));
            if (opened != E_INVALIDARG || !device || !IsWindow(hwnd) || GetTickCount64() >= deadline)
                break;
            Sleep(16);
        }
        check(opened, "无法跟随该窗口，请尝试固定区域");
        phase = "窗口尺寸";
        size = target.Size();
        if (size.Width < 1 || size.Height < 1)
            throw std::runtime_error("没有可用的窗口画面，请将目标窗口移回屏幕");
        if (!device) {
            ComPtr<IDXGIDevice> bridge;
            check(gpu.As(&bridge), "获取图形设备失败");
            winrt::com_ptr<IInspectable> inspectable;
            check(CreateDirect3D11DeviceFromDXGIDevice(bridge.Get(), inspectable.put()), "显卡接口不可用");
            device = inspectable.as<dx::Direct3D11::IDirect3DDevice>();
        }
        phase = "帧池 " + std::to_string(size.Width) + "x" + std::to_string(size.Height);
        pool = cap::Direct3D11CaptureFramePool::CreateFreeThreaded(device, format, 2, size);
        phase = "创建捕获会话";
        session = pool.CreateCaptureSession(target);
        phase = "关闭内置光标";
        session.IsCursorCaptureEnabled(false);
        phase = "开始捕获";
        session.StartCapture();
    }
    bool read(Surface& image) {
        auto frame = pool.TryGetNextFrame();
        if (!frame)
            return false;
        auto sz = frame.ContentSize();
        if (sz.Width < 1 || sz.Height < 1)
            return false;
        if (size.Width != sz.Width || size.Height != sz.Height) {
            frame.Close();
            size = sz;
            pool.Recreate(device, format, 2, size);
            staging.Reset();
            return false;
        }
        auto access = frame.Surface().as<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        ComPtr<ID3D11Texture2D> tex;
        check(access->GetInterface(IID_PPV_ARGS(&tex)), "读取窗口纹理失败");
        if (!staging) {
            D3D11_TEXTURE2D_DESC d{};
            tex->GetDesc(&d);
            d.Usage = D3D11_USAGE_STAGING;
            d.BindFlags = d.MiscFlags = 0;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            check(gpu->CreateTexture2D(&d, nullptr, &staging), "窗口太大，无法分配帧缓冲");
        }
        image.resize(size.Width, size.Height);
        context->CopyResource(staging.Get(), tex.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "图形设备丢失");
        for (int y = 0; y < image.h; ++y)
            memcpy(image.pixels + y * image.w, static_cast<BYTE*>(map.pData) + size_t(y) * map.RowPitch, image.w * 4);
        context->Unmap(staging.Get(), 0);
        return true;
    }
    void close() {
        try {
            if (session)
                session.Close();
            if (pool)
                pool.Close();
        } catch (...) {
        }
        session = nullptr;
        pool = nullptr;
        target = nullptr;
        staging.Reset();
    }
    ~Impl() { close(); }
};
WindowCapture::WindowCapture(HWND hwnd) : impl(std::make_unique<Impl>()) {
    resume(hwnd);
}
void WindowCapture::suspend() {
    if (active())
        impl->close();
}
bool WindowCapture::active() const {
    return bool(impl->session);
}
void WindowCapture::resume(HWND hwnd) {
    try {
        impl->start(hwnd);
    } catch (const winrt::hresult_error& e) {
        impl->close();
        throw std::runtime_error(impl->phase + "，窗口采集不可用，可改用固定区域。" + utf8(e.message().c_str()));
    }
}
bool WindowCapture::next(Surface& f) {
    try {
        return impl->read(f);
    } catch (const winrt::hresult_error& e) {
        throw std::runtime_error("窗口采集中断。" + utf8(e.message().c_str()));
    }
}
WindowCapture::~WindowCapture() = default;
} // namespace cf

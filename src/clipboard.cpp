#include "clipboard.h"
#include "storage.h"
namespace cf {
namespace {
// Prepare every representation before opening the clipboard. Never clear it
// just because reading an image failed or a recording was moved.
class Block {
    HGLOBAL handle = nullptr;
    void* bytes = nullptr;

  public:
    Block() = default;
    Block(const Block&) = delete;
    Block& operator=(const Block&) = delete;
    ~Block() {
        if (bytes)
            GlobalUnlock(handle);
        if (handle)
            GlobalFree(handle);
    }
    void* allocate(size_t size) {
        handle = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
        if (!handle || !(bytes = GlobalLock(handle)))
            throw std::runtime_error("剪贴板内存不足，请从历史重试");
        return bytes;
    }
    bool publish(const MediaClipboard& clipboard, UINT format) {
        if (!format || !bytes)
            return false;
        GlobalUnlock(handle);
        bytes = nullptr;
        if (!clipboard.set(format, handle))
            return false;
        handle = nullptr; // ownership transferred to Windows
        return true;
    }
};

void imageBlocks(const fs::path& file, Block& encoded, Block& dib) {
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    auto length = input.tellg();
    if (length <= 0 || uint64_t(length) > 512ull * 1024 * 1024)
        throw std::runtime_error("无法读取截图");
    input.seekg(0);
    if (!input.read(static_cast<char*>(encoded.allocate(size_t(length))), length))
        throw std::runtime_error("截图读取不完整");

    // Windows synthesizes CF_BITMAP from CF_DIB for older applications.
    Gdiplus::Bitmap image(file.c_str());
    const int w = image.GetWidth(), h = image.GetHeight();
    if (image.GetLastStatus() != Gdiplus::Ok || w <= 0 || h <= 0 || int64_t(w) * h > 120000000)
        throw std::runtime_error("无法解码截图");
    const auto stride = size_t(w) * 4;
    auto info = static_cast<BITMAPINFOHEADER*>(dib.allocate(sizeof(BITMAPINFOHEADER) + stride * h));
    info->biSize = sizeof(*info);
    info->biWidth = w;
    info->biHeight = h;
    info->biPlanes = 1;
    info->biBitCount = 32;
    info->biCompression = BI_RGB;
    info->biSizeImage = DWORD(stride * h);
    Gdiplus::BitmapData pixels{};
    Gdiplus::Rect bounds(0, 0, w, h);
    if (image.LockBits(&bounds, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &pixels) != Gdiplus::Ok)
        throw std::runtime_error("无法复制截图像素");
    auto dest = reinterpret_cast<BYTE*>(info + 1);
    for (int y = 0; y < h; ++y)
        memcpy(dest + (h - 1 - y) * stride, static_cast<const BYTE*>(pixels.Scan0) + ptrdiff_t(y) * pixels.Stride,
               stride);
    image.UnlockBits(&pixels);
}
} // namespace

void MediaClipboard::copy(HWND owner, const fs::path& file) const {
    if (!isClip(file) || !file.is_absolute())
        throw std::runtime_error("素材已被移走，请刷新历史");
    publishFiles(owner, {file}, file.extension() == L".png" ? file : fs::path{});
}
void MediaClipboard::publishFiles(HWND owner, const vector<fs::path>& paths, const fs::path& preview) const {
    if (paths.empty())
        throw std::runtime_error("未选择素材");
    const bool image = !preview.empty();
    Block png, dib, files, effect;
    if (image)
        imageBlocks(preview, png, dib);

    // CF_HDROP is a shell file transfer, not pasted text. Even a large MP4
    // needs only a double-NUL-terminated filename in the clipboard itself.
    wstring name;
    for (auto& file : paths) {
        if (!file.is_absolute() || !fs::is_regular_file(file))
            throw std::runtime_error("素材已被移走");
        name.append(file.native());
        name += L'\0';
    }
    auto drop = static_cast<DROPFILES*>(files.allocate(sizeof(DROPFILES) + (name.size() + 1) * sizeof(wchar_t)));
    drop->pFiles = sizeof(*drop);
    drop->fWide = TRUE;
    memcpy(drop + 1, name.data(), name.size() * sizeof(wchar_t));
    *static_cast<DWORD*>(effect.allocate(sizeof(DWORD))) = DROPEFFECT_COPY;
    const UINT raw = image ? RegisterClipboardFormatW(L"PNG") : 0;
    const UINT preferred = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    for (int attempt = 0; !open(owner); ++attempt) {
        if (attempt >= 10)
            throw std::runtime_error("剪贴板正被占用，可再次复制");
        Sleep(20);
    }
    bool ok = empty() != FALSE;
    if (ok) {
        if (image) {
            bool encoded = png.publish(*this, raw);
            bool bitmap = dib.publish(*this, CF_DIB);
            ok = encoded || bitmap;
        }
        ok = files.publish(*this, CF_HDROP) && ok;
        effect.publish(*this, preferred);
    }
    close();
    if (!ok)
        throw std::runtime_error("未能完整复制素材，可再次复制");
}
} // namespace cf

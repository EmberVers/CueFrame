#pragma once
#include "studio.h"
#include "fixtures.h"
#include "plugin.h"

namespace cf {
struct ClipboardProbe {
    inline static ComPtr<IDataObject> object;
    inline static bool busy = false;
    inline static int attempts = 0;

    static FORMATETC format(UINT id) { return {CLIPFORMAT(id), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; }
    static BOOL WINAPI open(HWND) {
        ++attempts;
        return !busy;
    }
    static BOOL WINAPI empty() {
        object.Reset();
        return SUCCEEDED(SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_PPV_ARGS(&object)));
    }
    static HANDLE WINAPI set(UINT id, HANDLE block) {
        auto type = format(id);
        STGMEDIUM data{};
        data.tymed = TYMED_HGLOBAL;
        data.hGlobal = static_cast<HGLOBAL>(block);
        return SUCCEEDED(object->SetData(&type, &data, TRUE)) ? block : nullptr;
    }
    static BOOL WINAPI close() { return TRUE; }
    static bool has(UINT id) {
        auto type = format(id);
        return object->QueryGetData(&type) == S_OK;
    }
    struct Read {
        STGMEDIUM payload{};
        explicit Read(UINT id) {
            auto type = format(id);
            require(SUCCEEDED(object->GetData(&type, &payload)) && payload.tymed == TYMED_HGLOBAL,
                    "cannot read the private shell data object");
        }
        ~Read() { ReleaseStgMedium(&payload); }
        HGLOBAL get() const { return payload.hGlobal; }
    };
    static void verify(const fs::path& expected, const string& content, bool image) {
        require(object != nullptr, "no shell data object");
        require(!has(CF_UNICODETEXT) && !has(CF_TEXT), "a path or prompt leaked into clipboard text");
        Read paths(CF_HDROP);
        auto files = static_cast<HDROP>(paths.get());
        wchar_t name[2048]{};
        require(files && DragQueryFileW(files, 0xffffffff, nullptr, 0) == 1 &&
                    DragQueryFileW(files, 0, name, DWORD(std::size(name))) && fs::path(name) == expected,
                "paste did not yield exactly one saved file");
        Read operation(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT));
        auto kind = operation.get();
        auto effect = static_cast<DWORD*>(GlobalLock(kind));
        require(effect && *effect == DROPEFFECT_COPY, "wrong drop effect");
        GlobalUnlock(kind);
        const auto raw = RegisterClipboardFormatW(L"PNG");
        require(!!has(raw) == image && !!has(CF_DIB) == image, "missing image or stale image when copying MP4");
        if (image) {
            Read encodedImage(raw);
            auto png = encodedImage.get();
            auto encoded = GlobalLock(png);
            require(encoded && GlobalSize(png) >= content.size() && !memcmp(encoded, content.data(), content.size()),
                    "clipboard PNG differs from the export");
            GlobalUnlock(png);
            Read bitmap(CF_DIB);
            auto dib = bitmap.get();
            auto info = static_cast<const BITMAPINFOHEADER*>(GlobalLock(dib));
            require(info && info->biWidth == 13 && info->biHeight == 7 && info->biBitCount == 32, "bad bitmap size");
            const auto* rgb = reinterpret_cast<const uint32_t*>(info + 1);
            require((rgb[6 * 13] & 0xffffff) == 0x295aff && (rgb[0] & 0xffffff) == 0x83cf26,
                    "clipboard bitmap flipped or colors changed");
            GlobalUnlock(dib);
        }

        auto pasted = data() / (L"paste-" + expected.filename().wstring());
        fs::copy_file(name, pasted, fs::copy_options::overwrite_existing);
        require(readFile(pasted) == content, "pasted file was altered");
    }
    static void test(const fs::path& dir, json& doc) {
        const auto movie = fs::path(wide(readJson(dir / L"sync.json").at("file").get<string>()));
        require(movie.parent_path() == dir && movie.extension() == L".mp4" && !readFile(movie).empty(),
                "run --sync first");
        retentionDays(3);
        Studio host;
        host.clipboard = MediaClipboard{open, empty, set, close};
        doc["sink"] = "Windows Shell IDataObject; system clipboard untouched";
        host.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"Clipboard fixture", WS_POPUP,
                                    desktop().left - 2500, desktop().top - 2500, 420, 460, nullptr, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
        require(host.hwnd != nullptr, "no clipboard host");
        host.webReady = host.trayActive = true;
        auto id = host.ticket = token();
        writeFile(receipt(id), json{{"state", "pending"}}.dump());
        auto shot = clipName(false);
        Surface canvas(13, 7);
        std::fill_n(canvas.pixels, 91, 0xff295aff);
        canvas.pixels[78] = 0xff83cf26;
        canvas.png(shot);
        const auto pixels = readFile(shot);
        const auto photo = clips() / shot.filename();
        // The side capture must not consume the existing draft, change its destination,
        // or return the main UI to the launcher while the user is demonstrating a bug.
        host.current = shot;
        auto side = clipName(false);
        fs::copy_file(shot, side);
        host.copyObserved(side);
        verify(clips() / side.filename(), pixels, true);
        auto take = clipName(true);
        fs::copy_file(movie, take);
        host.observed = Result{take};
        host.endObserver();
        verify(clips() / take.filename(), readFile(movie), false);
        busy = true;
        auto locked = clipName(false);
        fs::copy_file(shot, locked);
        bool retained = false;
        try {
            host.copyObserved(locked);
        } catch (const std::exception& e) {
            retained = string(e.what()).find("历史") != string::npos;
        }
        busy = false;
        verify(clips() / take.filename(), readFile(movie), false);
        require(retained && lookup(clips() / locked.filename()).life == Life::expiring && !host.observed &&
                    !host.compact && host.ticket == id && host.current == shot && isDraft(shot) &&
                    readJson(receipt(id)) == json{{"state", "pending"}} && host.keyMode == Studio::KeyMode::offline,
                "observer interfered with the main draft, clipboard or panel ticket");
        doc["observer"] = "PNG and MP4, pending panel, protected draft and busy clipboard";
        host.result = Result{shot};
        host.endCapture();
        require(host.compact && IsWindowVisible(host.hwnd) && !IsIconic(host.hwnd) &&
                    GetForegroundWindow() != host.hwnd &&
                    (GetWindowLongPtrW(host.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) && !host.result &&
                    host.current.empty() && !host.confirming && host.canSwitch() &&
                    host.keyMode == Studio::KeyMode::normal,
                "auto-copy opened review or blocked hotkeys");
        require(host.ticket.empty() && readJson(receipt(id)) == json{{"state", "closed"}} && !host.waitingAck,
                "quick capture shared data with a panel");
        require(!fs::exists(shot) && lookup(photo).life == Life::expiring &&
                    abs(lookup(photo).expires - unixSeconds() - 3 * 86400LL) < 5,
                "retention policy not applied");
        verify(photo, pixels, true);
        doc["png"] = "raw PNG, bitmap, shell file, no text, visible bubble and closed ticket";

        busy = true;
        attempts = 0;
        auto draft = clipName(true);
        fs::copy_file(movie, draft);
        auto video = clips() / draft.filename();
        host.result = Result{draft};
        host.endCapture();
        busy = false;
        require(attempts > 1, "clipboard should retry short locks");
        require(isClip(video) && host.current == video && !isDraft(host.current) && !host.compact &&
                    IsWindowVisible(host.hwnd),
                "busy clipboard lost the recording or left an unsaved prompt");
        verify(photo, pixels, true);
        auto prior = lookup(video).revision;
        host.receive({{"action", "copy"}, {"name", utf8(video.filename().native())}});
        verify(video, readFile(movie), false);
        require(lookup(video).revision == prior, "retry reset retention");
        doc["contention"] = "recording kept, previous clipboard intact, retry passed";
        host.display(photo);
        host.receive({{"action", "copy"}, {"name", utf8(photo.filename().native())}});
        verify(photo, pixels, true);

        host.collapse(true);
        ShowWindow(host.hwnd, SW_HIDE);
        auto capture = clipName(true);
        fs::copy_file(movie, capture);
        const auto saved = clips() / capture.filename();
        host.result = Result{capture};
        host.endCapture();
        require(host.compact && IsWindowVisible(host.hwnd) && !IsIconic(host.hwnd) &&
                    GetForegroundWindow() != host.hwnd && host.current.empty() && !host.result && host.canSwitch(),
                "did not restore bubble after stop");
        host.routeKeys(Studio::KeyMode::offline);
        DestroyWindow(host.hwnd);
        verify(saved, readFile(movie), false);
        object.Reset();
        doc["mp4"] = "file paste after owner closed, no text, bubble restored";
    }
};
} // namespace cf

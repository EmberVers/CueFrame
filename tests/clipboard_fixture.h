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
        vector<string> notices;
        vector<json> events;
        host.observerNotice = [&](const string& text) { notices.push_back(text); };
        host.sent = [&](const json& event) { events.push_back(event); };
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
        require(notices.empty(), "successful side captures emitted a warning");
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
                    !host.closing && host.ticket == id && host.current == shot && isDraft(shot) &&
                    readJson(receipt(id)) == json{{"state", "pending"}} && host.keyMode == Studio::KeyMode::offline,
                "observer interfered with the main draft, clipboard or panel ticket");
        doc["observer"] = "PNG and MP4, pending panel, protected draft and busy clipboard";
        require(notices.empty(), "observer notified without a warning");
        busy = true;
        events.clear();
        auto sideWarned = clipName(true);
        fs::copy_file(movie, sideWarned);
        const auto sideWarnedSaved = clips() / sideWarned.filename();
        host.observed = Result{sideWarned, "磁盘空间不足，录制提前结束"};
        const HWND sideFocus = GetForegroundWindow();
        const bool sideVisible = IsWindowVisible(host.hwnd) != FALSE;
        host.endObserver();
        busy = false;
        require(notices.size() == 1, "side dual failure did not notify once");
        const auto& sideNotice = notices.front();
        require(sideNotice.find("磁盘空间不足，录制提前结束") != string::npos &&
                    sideNotice.find("复制失败") != string::npos &&
                    sideNotice.find("剪贴板正被占用") != string::npos &&
                    sideNotice.find("旁拍已保存到历史") != string::npos &&
                    sideNotice.find("素材已被移走") == string::npos,
                "side dual failure lost a reason or misreported history");
        require(isClip(sideWarnedSaved) && !isDraft(sideWarnedSaved) && !fs::exists(sideWarned) &&
                    lookup(sideWarnedSaved).life == Life::expiring && events.size() == 1 &&
                    events.front().value("event", "") == "historyChanged" && !host.observed && !host.observer &&
                    host.current == shot && isDraft(shot) && host.ticket == id && !host.waitingAck &&
                    !host.closing && (IsWindowVisible(host.hwnd) != FALSE) == sideVisible &&
                    GetForegroundWindow() == sideFocus && host.keyMode == Studio::KeyMode::offline &&
                    readJson(receipt(id)) == json{{"state", "pending"}},
                "side dual failure changed the main state or saved twice");
        notices.clear();
        events.clear();
        auto sideBlocked = clipName(true);
        fs::copy_file(movie, sideBlocked);
        const auto sideBlockedClip = clips() / sideBlocked.filename();
        HANDLE sideLock = CreateFileW(sideBlocked.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(sideLock != INVALID_HANDLE_VALUE, "cannot lock the side draft");
        bool sideSaveFailed = false;
        string sideSaveError;
        try {
            host.copyObserved(sideBlocked);
        } catch (const std::exception& e) {
            sideSaveFailed = true;
            sideSaveError = e.what();
        }
        require(sideSaveFailed && notices.empty() && events.empty() &&
                    sideSaveError.find("无法保存素材") != string::npos &&
                    sideSaveError.find("已保存") == string::npos &&
                    sideSaveError.find("历史") == string::npos && isDraft(sideBlocked) &&
                    fs::exists(sideBlocked) && !fs::exists(sideBlockedClip),
                "side save failure was reported as saved or moved into history");
        host.observed = Result{sideBlocked, "磁盘空间不足，录制提前结束"};
        const HWND blockedFocus = GetForegroundWindow();
        const bool blockedVisible = IsWindowVisible(host.hwnd) != FALSE;
        host.endObserver();
        CloseHandle(sideLock);
        require(notices.size() == 1 && events.empty(), "side save failure notified or announced history incorrectly");
        const auto& blockedNotice = notices.front();
        require(blockedNotice.find("磁盘空间不足，录制提前结束") != string::npos &&
                    blockedNotice.find(sideSaveError) != string::npos &&
                    blockedNotice.find("已保存") == string::npos &&
                    blockedNotice.find("历史") == string::npos &&
                    isDraft(sideBlocked) && fs::exists(sideBlocked) && !fs::exists(sideBlockedClip) &&
                    !host.observed && !host.observer && host.current == shot && isDraft(shot) &&
                    host.ticket == id && !host.waitingAck && !host.closing &&
                    (IsWindowVisible(host.hwnd) != FALSE) == blockedVisible && GetForegroundWindow() == blockedFocus &&
                    host.keyMode == Studio::KeyMode::offline &&
                    readJson(receipt(id)) == json{{"state", "pending"}},
                "side save failure changed the main state or falsely claimed history");
        fs::remove(sideBlocked);
        notices.clear();
        verify(clips() / take.filename(), readFile(movie), false);
        host.result = Result{shot};
        host.endCapture();
        require(host.webReady && IsWindowVisible(host.hwnd) && !IsIconic(host.hwnd) &&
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
        require(isClip(video) && host.current == video && !isDraft(host.current) && !host.pendingPreview.is_null() &&
                    IsWindowVisible(host.hwnd),
                "busy clipboard lost the recording or left an unsaved prompt");
        verify(photo, pixels, true);
        auto prior = lookup(video).revision;
        host.receive({{"action", "copy"}, {"name", utf8(video.filename().native())}});
        verify(video, readFile(movie), false);
        require(lookup(video).revision == prior, "retry reset retention");
        doc["contention"] = "recording kept, previous clipboard intact, retry passed";
        events.clear();
        busy = true;
        attempts = 0;
        auto warned = clipName(true);
        fs::copy_file(movie, warned);
        const auto warnedSaved = clips() / warned.filename();
        host.result = Result{warned, "磁盘空间不足，录制提前结束"};
        host.endCapture();
        busy = false;
        string warnedPreview;
        for (const auto& event : events)
            if (event.value("event", "") == "preview")
                warnedPreview = event.at("details").value("warning", "");
        require(attempts > 1 && isClip(warnedSaved) && !fs::exists(warned) &&
                    lookup(warnedSaved).life == Life::expiring && host.current == warnedSaved &&
                    !host.pendingPreview.is_null() && IsWindowVisible(host.hwnd) && !host.result &&
                    host.keyMode == Studio::KeyMode::normal,
                "main dual failure lost the saved preview or state");
        require(warnedPreview.find("磁盘空间不足，录制提前结束") != string::npos &&
                    warnedPreview.find("剪贴板正被占用") != string::npos &&
                    warnedPreview.find("素材已被移走") == string::npos,
                "main preview lost the recording warning or copy failure");
        verify(video, readFile(movie), false);
        host.receive({{"action", "copy"}, {"name", utf8(warnedSaved.filename().native())}});
        verify(warnedSaved, readFile(movie), false);
        events.clear();
        auto blocked = clipName(true);
        fs::copy_file(movie, blocked);
        const auto blockedClip = clips() / blocked.filename();
        HANDLE mainLock = CreateFileW(blocked.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(mainLock != INVALID_HANDLE_VALUE, "cannot lock the main draft");
        host.result = Result{blocked, "磁盘空间不足，录制提前结束"};
        host.endCapture();
        CloseHandle(mainLock);
        string blockedPreview;
        for (const auto& event : events)
            if (event.value("event", "") == "preview")
                blockedPreview = event.at("details").value("warning", "");
        require(isDraft(blocked) && fs::exists(blocked) && !fs::exists(blockedClip) &&
                    host.current == blocked && !host.pendingPreview.is_null() && IsWindowVisible(host.hwnd) &&
                    !host.result && host.keyMode == Studio::KeyMode::normal &&
                    blockedPreview.find("磁盘空间不足，录制提前结束") != string::npos &&
                    blockedPreview.find("无法保存素材") != string::npos &&
                    blockedPreview.find("已保存") == string::npos &&
                    blockedPreview.find("历史") == string::npos,
                "main save failure was reported as saved or lost its warning");
        fs::remove(blocked);
        doc["failures"] = "early warning plus copy failure kept both reasons; save failure stayed unsaved";
        host.display(photo);
        host.receive({{"action", "copy"}, {"name", utf8(photo.filename().native())}});
        verify(photo, pixels, true);

        host.placeBubble();
        ShowWindow(host.hwnd, SW_HIDE);
        auto capture = clipName(true);
        fs::copy_file(movie, capture);
        const auto saved = clips() / capture.filename();
        host.result = Result{capture};
        host.endCapture();
        require(host.webReady && IsWindowVisible(host.hwnd) && !IsIconic(host.hwnd) &&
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

#pragma once
#include "board_store.h"
#include "board_association.h"

namespace cf {
// Same desktop binary resources and WebView2 bridge. Windows file pickers
// are replaced by fixed inputs and the clipboard by a private IDataObject.
void StudioProbe::boardDesktop(const fs::path& dir, json& doc) {
    using Clip = ClipboardProbe;
    setTestRoot(dir / L"profile");
    Studio s;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = Studio::dispatch;
    wc.lpszClassName = L"CueFrame.Board.Offscreen";
    RegisterClassExW(&wc);
    auto window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP,
                                  wc.lpszClassName, L"Board QA", WS_POPUP, desktop().left - 2400,
                                  desktop().top - 2400, 424, 462, nullptr, nullptr, wc.hInstance, &s);
    require(window != nullptr, "no board test window");
    s.clipboard = MediaClipboard{Clip::open, Clip::empty, Clip::set, Clip::close};
    auto js = [&](const wchar_t* code) { return script(s.canvas, code); };
    auto until = [&](const wchar_t* code, const char* why) { spin([&] { return js(code) == true; }, why, 15000); };
    auto key = [&](const wchar_t* ch, bool ctrl = false, bool shift = false) {
        auto evt =
            json{{"key", utf8(ch)}, {"bubbles", true}, {"cancelable", true}, {"ctrlKey", ctrl}, {"shiftKey", shift}};
        js((L"document.querySelector('.cf-viewport').dispatchEvent(new KeyboardEvent('keydown'," + wide(evt.dump()) +
            L"))")
               .c_str());
    };
    auto file = dir / L"节奏测试.frameref";
    auto inspectBars = [&](const string& name) {
        auto bounds = js(L"(()=>{const r=document.querySelector('.cf-media video').getBoundingClientRect();"
                         "return [r.left/innerWidth,r.top/innerHeight,r.right/innerWidth,r.bottom/innerHeight]})()");
        doc["bars"][name] = bounds;
        snap(s.canvas, dir / (name + ".png"));
    };
    auto still = dir / L"蓝色.png";
    auto gif = dir / L"动图.gif";
    auto movie = dir / L"test.mp4";
    // Test Open With only under a unique disposable key. No shell file
    // association or existing settings are read, changed or announced.
    {
        const wstring testKey = L"Software\\CueFrame.AssociationTest." + wide(token());
        HKEY hive{};
        DWORD disposition{};
        require(RegCreateKeyExW(HKEY_CURRENT_USER, testKey.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &hive,
                                &disposition) == ERROR_SUCCESS &&
                    disposition == REG_CREATED_NEW_KEY,
                "test key");
        struct Cleanup {
            HKEY key;
            const wstring& name;
            ~Cleanup() {
                RegCloseKey(key);
                RegDeleteTreeW(HKEY_CURRENT_USER, name.c_str());
            }
        } wipe{hive, testKey};
        const wchar_t owner[] = L"KeepMe";
        require(RegSetKeyValueW(hive, L".frameref", nullptr, REG_SZ, owner, sizeof(owner)) == ERROR_SUCCESS,
                "seed association");
        board::registerOpenWith(hive, executable());
        board::registerOpenWith(hive, executable());
        auto value = [&](const wchar_t* where) {
            wchar_t text[4096]{};
            DWORD bytes = sizeof(text);
            require(RegGetValueW(hive, where, nullptr, RRF_RT_REG_SZ, nullptr, text, &bytes) == ERROR_SUCCESS,
                    "test value");
            return wstring(text);
        };
        require(value(L".frameref") == owner && value(L"CueFrame.Board.1\\shell\\open\\command") ==
                                                    L"\"" + executable().native() + L"\" --board \"%1\"",
                "wrong handler or default overwritten");
        require(RegGetValueW(hive, L".frameref\\OpenWithProgids", L"CueFrame.Board.1", RRF_RT_REG_NONE, nullptr,
                             nullptr, nullptr) == ERROR_SUCCESS &&
                    RegGetValueW(hive, L".pur", nullptr, RRF_RT_ANY, nullptr, nullptr, nullptr) ==
                        ERROR_FILE_NOT_FOUND,
                "unexpected file type change");
        doc["openWith"] = "existing default and .pur preserved";
    }
    auto draft = clipName(false);
    fs::copy_file(still, draft);
    auto original = keep(draft, true);
    auto singleCopy = [&](const string& suffix) {
        spin([&] { return Clip::object && !s.desk.busy(); }, "clipboard result missing", 15000);
        require(Clip::has(CF_HDROP) && !Clip::has(CF_TEXT) && !Clip::has(CF_UNICODETEXT), "copied a path");
        Clip::Read paths(CF_HDROP);
        auto h = static_cast<HDROP>(paths.get());
        wchar_t buf[2048]{};
        require(DragQueryFileW(h, 0xffffffff, nullptr, 0) == 1 && DragQueryFileW(h, 0, buf, 2048),
                "expected single item");
        require(fs::is_regular_file(buf) && board::extension(buf) == suffix, "wrong clipboard extension");
        return fs::path(buf);
    };
    try {
        s.fitFrame();
        ShowWindow(window, SW_SHOWNOACTIVATE);
        s.launchWeb();
        spin([&] { return s.webReady; }, "WebView2 not ready", 16000);
        delay(180);
        RECT anchor{};
        GetWindowRect(window, &anchor);
        auto bubble = [&] {
            RECT r{};
            require(GetWindowRect(window, &r) && EqualRect(&r, &anchor) && IsWindowVisible(window) &&
                        !IsIconic(window) && (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST),
                    "bubble moved, vanished or lost topmost status");
        };
        bubble();
        snap(s, dir / "bubble.png");
        // No global input or system clipboard changes. Exercise the real
        // WebView button and WM_HOTKEY handlers against synthetic text.
        require(s.bindings[recognizeSlot] == Binding{MOD_CONTROL, VK_F2}, "recognition default changed");
        const auto recognizeKey = [&] {
            // Another copy of CueFrame can own the OS registration during QA.
            const bool owned = std::exchange(s.owned[recognizeSlot], true);
            SendMessageW(window, WM_HOTKEY, hotStart + recognizeSlot, MAKELPARAM(MOD_CONTROL, VK_F2));
            s.owned[recognizeSlot] = owned;
        };
        s.testClipboardText = [] { return L"not a link"; };
        clickButton(s, L"#bubbleRecognize");
        spin([&] { return s.recognitionMessage.find("没有视频链接") != string::npos; },
             "missing invalid text feedback");
        require(!s.canvas.hwnd && IsWindowVisible(s.bubbleTip.handle()),
                "invalid text opened a board or hid feedback");
        s.testClipboardText = [] { return L"https://example.org/movie?token=private"; };
        recognizeKey();
        require(!s.recognition.joinable() && s.recognitionMessage.find("链接无效") != string::npos,
                "credential-bearing link accepted");
        s.testClipboardText = [] { return L"【合成演示】复制这个地址 https://example.org/movie.mp4?id=42。"; };
        s.testLinkProbe = [](const string&, std::stop_token) -> json { throw std::runtime_error("视频链接已失效"); };
        recognizeKey();
        spin([&] { return !s.recognition.joinable(); }, "failed video did not settle");
        require(!s.canvas.hwnd && s.recognitionMessage == "视频链接已失效" && IsWindowVisible(s.bubbleTip.handle()),
                "failed recognition changed the board");
        s.testLinkProbe = [](const string&, std::stop_token stop) {
            while (!stop.stop_requested())
                Sleep(5);
            return json{{"title", "stale"}, {"heights", json::array()}};
        };
        recognizeKey();
        spin(
            [&] {
                return script(s, L"document.querySelector('#bubbleRecognize').getAttribute('aria-busy')") == "true";
            },
            "recognition did not show progress");
        require(SendMessageW(window, InstanceGate::inspect, 2, 0) & InstanceGate::linkBusy,
                "missing active recognition");
        clickButton(s, L"#bubbleRecognize");
        spin([&] { return !s.recognition.joinable(); }, "recognition cancellation blocked");
        require(!(SendMessageW(window, InstanceGate::inspect, 2, 0) & InstanceGate::linkBusy),
                "stale recognition status");
        require(!s.canvas.hwnd && s.recognitionMessage == "已取消识别", "cancel created a card");
        s.testLinkProbe = [](const string& url, std::stop_token) {
            if (url != "https://example.org/movie.mp4?id=42")
                throw std::runtime_error("wrong share URL");
            return json{{"title", "测试视频 · 弹跳节奏"}, {"heights", {1080, 720}}, {"merge", {1080}}};
        };
        bubble();
        clickButton(s, L"#bubbleBoard");
        spin([&] { return s.desk.active && s.desk.mounted && IsWindowVisible(s.canvas.hwnd); },
             "bubble failed to open independent board", 16000);
        HWND canvas = s.canvas.hwnd;
        require(canvas != window && s.web.Get() != s.canvas.web.Get(), "board reused bubble window");
        bubble();
        js(L"window.qaErrors=[];window.qaBridge=[];window.addEventListener('error',e=>qaErrors.push(e.message));"
           "window.chrome.webview.addEventListener('message',e=>{if(e.data.event==='board')"
           "qaBridge.push([e.data.what,e.data.op,e.data.id,e.data.error||''])})");
        // The first asynchronous restore can finish before the QA listener attaches.
        spin([&] { return fs::exists(board::home() / L"session.json") && !s.desk.busy(); }, "no board draft");
        until(L"!!document.querySelector('.cf-welcome:not([hidden])') && "
              "document.body.dataset.surface==='board' && !document.getElementById('studio').offsetWidth",
              "wrong dedicated surface");
        require(SendMessageW(window, InstanceGate::inspect, 0, 0) == InstanceGate::boardView,
                "board status unavailable");
        snap(s.canvas, dir / "empty.png");
        // Repack an independently generated scene with the production writer,
        // reopen via the same WM_COPYDATA path as Windows Open With.
        const auto example = dir / L"CueFrame 弹跳节奏.frameref";
        board::pack(example, board::load(dir / L"scene.frameref"));
        COPYDATASTRUCT packet{InstanceGate::activateBoard, DWORD(example.native().size() * sizeof(wchar_t)),
                              (void*)example.c_str()};
        require(SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&packet)), "Open With rejected");
        until(L"document.querySelectorAll('.cf-media').length===6 && "
              L"document.querySelectorAll('.cf-region').length===2 && "
              "document.querySelector('.cf-media video')?.readyState>=2 && document.querySelector('.cf-media "
              "canvas')?.width===640 && "
              "[...document.querySelectorAll('.cf-media img')].every(im=>im.naturalWidth===640) && "
              "document.querySelector('.cf-title span').textContent==='CueFrame 弹跳节奏'",
              "sample scene incomplete");
        spin([&] { return !s.desk.busy(); }, "sample indexing");
        snap(s.canvas, dir / "scene.png");
        clickButton(s.canvas, L".cf-region-heading");
        key(L" ");
        until(L"!document.querySelector('.cf-media video').paused", "frame did not start movies");
        key(L" ");
        until(L"document.querySelector('.cf-media video').paused", "frame did not pause movies");
        clickButton(s.canvas, L".cf-media");
        until(L"document.querySelector('.cf-range-caption')?.textContent.includes('42')", "scene range");
        snap(s.canvas, dir / "scene-range.png");
        key(L"k", true);
        until(L"!document.querySelector('.cf-media')", "sample reset failed");
        doc["example"] = "WM_COPYDATA / video, GIF, labels, note, region playback";
        clickButton(s.canvas, L".cf-head [aria-label=本地素材]");
        until(L"!!document.querySelector('dialog[open] .cf-history-row')", "history did not populate");
        clickButton(s.canvas, L".cf-history-row");
        clickButton(s.canvas, L"dialog[open] .gate-dialog-actions button:last-child");
        until(L"document.querySelector('.cf-media img')?.naturalWidth===400", "history image not loaded");
        require(s.desk.dirty && !s.safeToRestart(), "dirty document not protected");
        // This CDP drag targets the isolated WebView, not the user's desktop.
        for (auto kind : {"dragEnter", "dragOver", "drop"}) {
            bool got = false;
            HRESULT status = E_PENDING;
            auto cb = Microsoft::WRL::Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
                [&](HRESULT hr, LPCWSTR) {
                    status = hr;
                    got = true;
                    return S_OK;
                });
            json drop = {{"type", kind},
                         {"x", 420},
                         {"y", 320},
                         {"data",
                          {{"items", json::array()},
                           {"files", json::array({utf8(gif.native()), utf8(movie.native())})},
                           {"dragOperationsMask", 1}}}};
            check(s.canvas.web->CallDevToolsProtocolMethod(L"Input.dispatchDragEvent", wide(drop.dump()).c_str(), cb.Get()),
                  "drag refused");
            spin([&] { return got; }, "drag did not arrive");
            check(status, "WebView2 drag failed");
        }
        until(L"document.querySelector('.cf-media video')?.videoWidth===512 && "
              "document.querySelector('.cf-media canvas')?.width===192 && "
              "document.querySelector('.cf-frame-box:not([hidden])')?.textContent.includes('96')",
              "video, GIF or frame count missing");
        key(L" ");
        key(L"Escape");
        key(L"a");
        // Selection and fit are painted on the next animation frame. Offscreen
        // WebViews can take longer than a fixed delay to update hit targets.
        until(L"!document.querySelector('.cf-media.picked')", "could not clear imported selection");
        clickButton(s.canvas, L".cf-world .cf-media:has(video)");
        until(L"document.querySelectorAll('.cf-media.picked').length===1 && "
              "!!document.querySelector('.cf-media.picked.primary video') && "
              "document.querySelector('.cf-frame-box input').getClientRects().length>0",
              "video not selected for frame input");
        key(L"Home");
        auto seek = [&](int frame) {
            js((L"(()=>{const f=document.querySelector('.cf-frame-box input');f.focus();f.value='" +
                std::to_wstring(frame) +
                L"';f.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true}));})()")
                   .c_str());
        };
        seek(24);
        until(L"document.querySelector('.cf-time-rail').getAttribute('aria-valuenow')==='24' && "
              "Math.abs(document.querySelector('.cf-media video').currentTime-23/24)<.01",
              "start frame not reached");
        key(L"[");
        seek(65);
        until(L"document.querySelector('.cf-time-rail').getAttribute('aria-valuenow')==='65'",
              "end frame not reached");
        key(L"]");
        until(L"document.querySelector('.cf-range-caption').textContent.includes('42') && "
              "Math.abs(document.querySelector('.cf-media video').currentTime-64/24)<.01",
              "bad seek or inclusive range");
        doc["range"] = js(L"document.querySelector('.cf-range-caption').textContent");
        inspectBars("timeline");
        key(L"k");
        until(L"document.querySelectorAll('.cf-media').length===4 && document.querySelectorAll('.cf-media "
              L"video').length===2",
              "range extraction failed");
        Clip::object.Reset();
        key(L"c", true);
        fs::copy_file(singleCopy(".mp4"), dir / L"taken.mp4", fs::copy_options::overwrite_existing);
        key(L"s", false, true);
        until(L"document.querySelectorAll('.cf-media').length===5 && document.querySelector('.cf-media:last-child "
              L"img')?.naturalWidth===512",
              "full-size still not rendered");
        clickButton(s.canvas, L".cf-world .cf-media:last-child");
        Clip::object.Reset();
        key(L"c", true);
        auto copy = singleCopy(".png");
        require(Clip::has(CF_DIB) && Clip::has(RegisterClipboardFormatW(L"PNG")), "missing PNG or bitmap");
        fs::copy_file(copy, dir / L"taken.png", fs::copy_options::overwrite_existing);
        // Inject only the target path, keeping the real Ctrl+S, ZIP writer,
        // session assignment, async completion and re-open path.
        s.desk.file = file;
        key(L"s", true);
        until(L"!!document.querySelector('dialog[open]')", "no portable-media warning");
        clickButton(s.canvas, L"dialog[open] .gate-dialog-actions button:last-child");
        spin([&] { return !s.desk.dirty && !s.desk.busy() && fs::exists(file); }, "no saved board");
        until(L"document.querySelector('.cf-title span').textContent==='节奏测试'", "wrong file label");
        auto portable = board::load(file);
        require(portable.at("nodes").size() == 5, "portable document incomplete");
        const auto& clip = portable.at("nodes").at(3);
        auto exportItem = [&](const char* mode, const wchar_t* target) {
            json item = {{"mode", mode}, {"key", clip.at("key")}, {"first", 24}, {"last", 65}};
            board::Request req{{{"op", "export"}, {"items", json::array({item})}}, {}, dir / target};
            board::execute(req, {}, [](const json&) {});
        };
        exportItem("frame", L"帧导出.png");
        exportItem("clip", L"片段导出.mp4");
        require(readFile(dir / L"帧导出.png") == readFile(copy), "exported PNG and copied frame differ");
        Clip::object.Reset();
        key(L"a", true);
        key(L"c", true);
        spin([&] { return Clip::object && !s.desk.busy(); }, "multiple file copy", 12000);
        {
            Clip::Read files(CF_HDROP);
            auto drop = static_cast<HDROP>(files.get());
            require(DragQueryFileW(drop, 0xffffffff, nullptr, 0) == 5 && !Clip::has(CF_UNICODETEXT),
                    "multi-copy incomplete");
            auto bytes = [&](int index) {
                wchar_t name[2048]{};
                require(DragQueryFileW(drop, index, name, 2048) > 0, "missing copied filename");
                return readFile(name);
            };
            require(bytes(0) == readFile(still) && bytes(1) == readFile(gif) && bytes(2) == readFile(movie) &&
                        bytes(3) != readFile(movie) && bytes(4) == readFile(copy),
                    "original or segment bytes incorrect");
            doc["multi"] = 5;
        }
        key(L"k", true);
        until(L"!!document.querySelector('.cf-welcome:not([hidden])') && !document.querySelector('.cf-media')",
              "new board failed");
        s.desk.requested = file;
        s.showBoard();
        until(L"document.querySelectorAll('.cf-media').length===5 && document.querySelectorAll('.cf-media "
              L"video').length===2 "
              "&& [...document.querySelectorAll('.cf-media video')].every(v=>v.readyState>=2&&v.paused)",
              "reopened media not paused");
        key(L"a");
        delay(80);
        inspectBars("reopened");
        require(lookup(original).life == Life::pinned, "board changed history pin");
        // Only drive the suspend/resume and completion paths. Never sample a real desktop or mic.
        auto ordinary = clipName(false);
        fs::copy_file(still, ordinary);
        s.suspendCaptureTools();
        // An unstarted overlay is a sentinel only, so no desktop pixels are accessed.
        s.overlay = s.makeOverlay();
        require(!IsWindowVisible(window) && IsWindowVisible(canvas), "ordinary capture hid the reference board");
        clickButton(s.canvas, L".cf-head [aria-label=本地素材]");
        until(L"!!document.querySelector('dialog[open] .cf-history-row')", "visible board became inert");
        clickButton(s.canvas, L"dialog[open] .gate-dialog-actions button:first-child");
        until(L"!document.querySelector('dialog[open]')", "history didn't close");
        clickButton(s.canvas, L".cf-head [aria-label=截图到画板]");
        until(L"qaBridge.some(r=>r[0]==='notice')", "missing nested-capture warning");
        require(!s.desk.capture && IsWindowVisible(canvas), "ordinary capture became a board capture");
        s.result = Result{ordinary};
        s.endCapture();
        bubble();
        require(!s.desk.busy() && isClip(clips() / ordinary.filename()) &&
                    js(L"document.querySelectorAll('.cf-media').length") == 5,
                "an unrelated capture entered the board");
        const auto shot = clipName(false);
        fs::copy_file(still, shot);
        s.desk.capture = true;
        s.sendBoard({{"event", "board"}, {"what", "capturing"}});
        s.suspendCaptureTools();
        require(!IsWindowVisible(window) && !IsWindowVisible(canvas), "capture-to-board left its tools visible");
        s.result = Result{shot};
        s.endCapture();
        until(L"document.querySelectorAll('.cf-media').length===6", "finished shot was not added");
        require(s.desk.active && IsWindowVisible(canvas) && isClip(clips() / shot.filename()),
                "capture did not return to the board and retain its normal saved file");
        bubble();
        key(L"F11");
        spin([&] { return s.canvas.fullscreen; }, "board didn't enter fullscreen");
        bubble();
        key(L"Escape");
        spin([&] { return !s.canvas.fullscreen; }, "board didn't exit fullscreen");
        s.receiveBoard({{"op", "top"}, {"value", true}});
        require(GetWindowLongPtrW(canvas, GWL_EXSTYLE) & WS_EX_TOPMOST, "board not pinned");
        clickButton(s, L"#bubbleSettings");
        spin([&] { return s.prefs.ready && IsWindowVisible(s.prefs.hwnd); }, "settings missing alongside board",
             12000);
        require(GetWindowLongPtrW(s.prefs.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST, "pinned board obscured settings");
        SendMessageW(s.prefs.hwnd, WM_ACTIVATE, WA_INACTIVE, 0);
        require(!(GetWindowLongPtrW(s.prefs.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST), "settings stayed pinned");
        s.receiveBoard({{"op", "top"}, {"value", false}});
        s.openLibrary();
        spin([&] { return s.library.ready && IsWindowVisible(s.library.hwnd); }, "history missing alongside board",
             12000);
        bubble();
        for (auto h : {window, canvas, s.prefs.hwnd, s.library.hwnd}) {
            require(IsWindowVisible(h) && (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) &&
                        MonitorFromWindow(h, MONITOR_DEFAULTTONULL) == nullptr,
                    "unexpected desktop or taskbar window");
        }
        require(s.prefs.hwnd != canvas && s.library.hwnd != canvas && s.prefs.hwnd != s.library.hwnd &&
                    s.prefs.hwnd != window && s.library.hwnd != window,
                "shared tool window");
        clickButton(s.canvas, L".cf-head [aria-label=关闭画板]");
        spin([&] { return !s.desk.active && !IsWindowVisible(canvas); }, "close did not hide board");
        bubble();
        require(IsWindowVisible(s.prefs.hwnd) && IsWindowVisible(s.library.hwnd) && s.desk.dirty &&
                    !s.safeToRestart(),
                "closing board disrupted other windows or lost the draft");
        clickButton(s, L"#bubbleBoard");
        until(L"document.querySelector('#refBoard').offsetWidth>0 && document.querySelectorAll('.cf-media').length===6",
              "board did not survive return");
        require(canvas == s.canvas.hwnd && IsWindowVisible(canvas), "board was not reused");
        SendMessageW(s.prefs.hwnd, WM_CLOSE, 0, 0);
        require(!IsWindowVisible(s.prefs.hwnd) && IsWindowVisible(s.library.hwnd) && IsWindowVisible(canvas),
                "settings closed another tool");
        SendMessageW(s.library.hwnd, WM_CLOSE, 0, 0);
        require(!IsWindowVisible(s.library.hwnd) && IsWindowVisible(canvas), "history closed board");
        bubble();
        doc["independent"] = true;
        doc["errors"] = js(L"qaErrors");
        require(doc.at("errors").empty(), "script errors");
        doc["events"] = js(L"qaBridge.filter(e=>e[0]==='result')");
        doc["count"] = board::restore().at("doc").at("nodes").size();
        require(doc.at("count") == 6, "session not persisted");
        s.hideBoard();
        recognizeKey();
        until(L"document.querySelector('.cf-link strong')?.textContent==='测试视频 · 弹跳节奏' && "
              L"document.querySelector('.cf-link')?.innerText.includes('选择清晰度并下载')", "no ready link card");
        require(IsWindowVisible(canvas) && s.desk.active && !s.desk.busy(),"recognized link didn't reuse board");
        snap(s.canvas,dir / L"recognized.png");
        s.recognitionMessage.clear();
        clickButton(s,L"#bubbleRecognize");
        spin([&]{return !s.recognitionMessage.empty() && !s.recognition.joinable();},"repeat recognition blocked");
        delay(200);
        require(js(L"document.querySelectorAll('.cf-link').length===1 && document.querySelectorAll('.cf-media').length===6"
                   L" && !qaBridge.some(e=>e[1]==='probe'||e[1]==='download')")==true,
                "repeat recognition duplicated or auto-downloaded a link");
        key(L"z",true);
        until(L"!document.querySelector('.cf-link')", "link import wasn't a single undo step");
        bubble();
        doc["recognition"]="button, Ctrl+F2, failure, cancellation, share text, duplicate, reuse, single undo";
        s.quitFromTray();
        until(L"!!document.querySelector('dialog[open]')", "no dirty exit guard");
        clickButton(s.canvas, L"dialog[open] .gate-dialog-actions button:nth-child(2)");
        spin([&] { return !IsWindow(window); }, "keep draft and quit failed");
        doc["clipboard"] = "private IDataObject / HDROP, DIB, PNG";
    } catch (...) {
        if (s.canvas.web && IsWindow(window)) {
            doc["web"] = js(L"({errors:window.qaErrors,events:window.qaBridge?.slice(-20),text:document.body."
                            L"innerText.slice(-440)})");
            snap(s.canvas, dir / "failure.png");
            s.closing = true;
            DestroyWindow(window);
        }
        throw;
    }
}
} // namespace cf

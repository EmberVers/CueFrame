#pragma once
#include "studio.h"
#include "gate_tokens.h"
#include "instance.h"
#include "plugin.h"
#include <shlwapi.h>
#include <wtsapi32.h>
namespace cf {
void setTestRoot(const fs::path&);
struct StudioProbe {
    static void boardDesktop(const fs::path& dir, json& doc);
    // Non-activating, hidden processes exercise the same admission lock and
    // WM_COPYDATA/retirement handlers, with a separate class and data root.
    static int instance(const fs::path& dir, const string& group, int patch, string id, bool draft) {
        require(validToken(group) && patch > 0 && patch < 65536, "invalid test instance");
        auto root = dir / L"instances" / wide(group);
        setTestRoot(root / L"data");
        auto file = root / (std::to_wstring(GetCurrentProcessId()) + L".json");
        InstanceGate gate;
        const bool updateChild = id == "upgrade" || id == "start-failed";
        if (updateChild) {
            writeFile(root / "offer.json", json{{"pid", GetCurrentProcessId()}}.dump());
            const auto limit = now() + 4 * second;
            while (readJson(root / "allowed.json").value("pid", 0u) != GetCurrentProcessId() && now() < limit)
                Sleep(10);
            require(readJson(root / "allowed.json").value("pid", 0u) == GetCurrentProcessId(),
                    "missing update owner");
            if (id == "start-failed")
                return 0;
        }
        const bool uninvited = id == "uninvited";
        if (!validToken(id))
            id.clear();
        // The first upgrade in instances.py changes only the revision (0.2.4 -> 0.2.4.1).
        auto version = (2ULL << 32) | (patch == 5 ? (4ULL << 16) + 1 : uint64_t(patch) << 16);
        // Only the second process can see the window that owns the draft.
        if (patch == 5 && !draft)
            require(InstanceGate::windowStatus().value("version", "") == "0.2.4.1",
                    "revision lost from owner status");
        const bool legacy = patch == 1;
        if (!legacy && !gate.enter(id, version, false, updateChild || uninvited)) {
            writeFile(file, R"({"state":"redirected"})");
            return 0;
        }
        Studio s;
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = Studio::dispatch;
        // A pre-gate build really did exit on WM_CLOSE.
        if (legacy)
            wc.lpfnWndProc = [](HWND h, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
                return Studio::dispatch(h, msg == WM_CLOSE ? InstanceGate::retire : msg, wp, lp);
            };
        wc.lpszClassName = legacy ? L"CueFrame.Test.Legacy" : InstanceGate::windowClass();
        RegisterClassExW(&wc);
        auto h = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"Test", WS_POPUP, -2500,
                                 -2500, 1, 1, nullptr, nullptr, wc.hInstance, &s);
        require(h != nullptr, "test instance unavailable");
        if (draft) {
            s.current = clipName(false);
            writeFile(s.current, "synthetic draft");
        }
        if (!id.empty())
            require(s.activate(id), "initial activation failed");
        s.routeKeys(Studio::KeyMode::normal);
        gate.ready(h, version);
        if (legacy)
            SetWindowPos(h, HWND_BOTTOM, -24000, -24000, 1, 1, SWP_SHOWWINDOW | SWP_NOACTIVATE);
        else
            SetTimer(h, 5, 250, nullptr);
        string last;
        DWORD lastOffer = readJson(root / "allowed.json").value("pid", 0u);
        auto until = now() + 40 * second;
        while (IsWindow(h) && now() < until) {
            MSG m{};
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            if (!IsWindow(h))
                break;
            if (!s.updateProcess) {
                DWORD pid = readJson(root / "offer.json").value("pid", 0u);
                if (pid && pid != lastOffer && pid != GetCurrentProcessId()) {
                    lastOffer = pid;
                    s.updateProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                    require(s.updateProcess != nullptr, "cannot watch synthetic candidate");
                    s.updateDeadline = GetTickCount64() + 6000;
                    s.update.phase = "fetching";
                    s.webReady = true;
                    writeFile(root / "allowed.json", json{{"pid", pid}}.dump());
                }
            }
            if (s.updateProcess) {
                s.checkUpdateProcess();
                if (!s.updateProcess && s.update.phase == "failed") {
                    s.webReady = false;
                    writeFile(root / "retained.json", json{{"pid", lastOffer}, {"state", "retry"}}.dump());
                }
            }
            if (draft && fs::exists(root / L"save")) {
                s.current = keep(s.current, true);
                draft = false;
            }
            string state =
                json{{"state", "owner"},     {"version", patch},       {"ticket", s.ticket},
                     {"draft", draft},       {"ownsShot", s.owned[0]}, {"shot", utf8(s.bindings[0].caption())},
                     {"gain", s.config.gain}}
                    .dump();
            if (last != state) {
                writeFile(file, state);
                last = state;
            }
            if (fs::exists(root / L"stop"))
                PostMessageW(h, InstanceGate::retire, 0, 0);
            Sleep(10);
        }
        require(!IsWindow(h), "instance did not retire");
        return 0;
    }
    static void spin(std::function<bool()> ready, const char* what, int ms = 6000) {
        auto until = now() + ms * 10000LL;
        while (!ready()) {
            MSG m{};
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            if (now() > until)
                throw std::runtime_error(what);
            Sleep(5);
        }
    }
    static void delay(int ms) {
        auto t = now();
        spin([&]() { return now() - t > ms * 10000LL; }, "pump timeout");
    }
    static json script(auto& s, const wchar_t* script) {
        json result;
        bool got = false;
        auto cb = Microsoft::WRL::Callback<ICoreWebView2ExecuteScriptCompletedHandler>([&](HRESULT hr, LPCWSTR str) {
            if (SUCCEEDED(hr) && str)
                result = json::parse(utf8(str), nullptr, false);
            got = true;
            return S_OK;
        });
        check(s.web->ExecuteScript(script, cb.Get()), "script refused");
        spin([&]() { return got; }, "script not executed");
        return result;
    }
    // Verify the actual hit area in the offscreen WebView. No desktop input is generated.
    static void clickButton(auto& s, const wchar_t* selector) {
        const wstring bounds = wstring(L"(()=>{const r=document.querySelector('") + selector +
                               L"').getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]})()";
        auto point = script(s, bounds.c_str());
        for (auto kind : {"mousePressed", "mouseReleased"}) {
            bool got = false;
            HRESULT status = E_PENDING;
            auto callback = Microsoft::WRL::Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
                [&](HRESULT hr, LPCWSTR) {
                    status = hr;
                    got = true;
                    return S_OK;
                });
            json params = {
                {"type", kind}, {"x", point.at(0)}, {"y", point.at(1)}, {"button", "left"}, {"clickCount", 1}};
            check(s.web->CallDevToolsProtocolMethod(L"Input.dispatchMouseEvent", wide(params.dump()).c_str(),
                                                    callback.Get()),
                  "offscreen pointer refused");
            spin([&]() { return got; }, "no pointer callback");
            check(status, "offscreen pointer failed");
        }
    }
    static void snap(auto& s, fs::path path) {
        delay(230);
        ComPtr<IStream> stream;
        check(SHCreateStreamOnFileEx(path.c_str(), STGM_WRITE | STGM_CREATE | STGM_SHARE_EXCLUSIVE, 0, TRUE, nullptr,
                                     &stream),
              "no image stream");
        HRESULT result = S_FALSE;
        bool finished = false;
        auto cb = Microsoft::WRL::Callback<ICoreWebView2CapturePreviewCompletedHandler>([&](HRESULT hr) {
            result = hr;
            finished = true;
            return S_OK;
        });
        check(s.web->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream.Get(), cb.Get()),
              "cannot preview");
        spin([&]() { return finished; }, "no preview");
        check(result, "webview capture error");
    }
    static void checkCleanup(Studio& s, const fs::path& dir, const fs::path& movie, json& doc) {
        require(data() == dir / L"web-sandbox", "cleanup outside isolated WebView data");
        const auto png = dir / L"select.png";
        auto make = [&](wstring stamp, bool video = false, bool pin = false) {
            auto file = clips() / (L"CueFrame-" + stamp + L"-235959-" + wide(token().substr(0, 8)) +
                                   (video ? L".mp4" : L".png"));
            fs::copy_file(video ? movie : png, file);
            return keep(file, pin);
        };
        auto video = make(L"20991230", true), image = make(L"20991229");
        auto pinned = make(L"20991228", false, true);
        auto legacy = clips() / (L"CueFrame-20991227-235959-" + wide(token().substr(0, 8)) + L".png");
        fs::copy_file(png, legacy);
        auto draft = clipName(false);
        fs::copy_file(png, draft);
        vector<fs::path> batch;
        for (int i = 0; i < 31; ++i)
            batch.push_back(make(L"20991224"));
        auto tail = make(L"20010101");
        s.history();
        spin(
            [&] {
                return script(s.library, LR"(['.png','.mp4'].every(ext=>{
            const row=document.querySelector('#recent [data-name$="'+ext+'"]');
            const c=row?.querySelector('.history-thumb canvas');
            return c&&c.width>1&&c.width<=160&&c.height>1&&c.height<=96&&c.getBoundingClientRect().width>40
        }))") == true;
            },
            "PNG or MP4 thumbnail did not render");
        require(script(s.library, LR"(document.querySelectorAll('.history-entry').length===30 &&
                !document.querySelector('#moreHistory').hidden && !document.querySelector('#clearHistory').disabled &&
                !document.querySelector('#recent video'))") == true,
                "history batch or thumbnail playback incorrect");
        snap(s.library, dir / L"actual-history.png");
        script(
            s.library,
            LR"(document.querySelector('#clearHistory').dispatchEvent(new PointerEvent('pointerenter',{pointerType:'mouse'})))");
        spin(
            [&] {
                return script(s.library, LR"((()=>{
            const button=document.querySelector('#clearHistory'),tip=document.querySelector('[role=tooltip]:popover-open');
            if(!tip)return false;
            const b=button.getBoundingClientRect(),t=tip.getBoundingClientRect();
            return !button.textContent && button.getAttribute('aria-label')==='清理未固定' &&
                button.getAttribute('aria-describedby')===tip.id && tip.innerText.includes('清理未固定') &&
                tip.innerText.includes('项') && t.right<=innerWidth && t.top>=b.bottom && t.bottom<=innerHeight;
        })())") == true;
            },
            "missing or misplaced Gate cleanup tooltip");
        snap(s.library, dir / L"actual-cleanup-tip.png");
        script(s.library, LR"(document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true})))");
        require(script(s.library,
                       L"!document.getElementById('history').hidden && !document.querySelector('[role=tooltip]')") ==
                    true,
                "Escape dismissed more than the hint");
        doc["cleanupHint"] = true;
        auto ask = [&] {
            script(s.library, L"document.getElementById('clearHistory').click()");
            spin([&] { return s.confirming; }, "cleanup did not request a single confirmation");
            require(script(s.library, L"document.querySelectorAll('dialog[open]').length===1 && "
                                      L"document.getElementById('cleanupDialog').open") == true,
                    "wrong confirmation opened");
        };
        auto confirm = [&] {
            script(
                s.library,
                LR"(Array.from(document.querySelectorAll('#cleanupDialog button')).find(b=>b.textContent==='永久删除').click())");
            spin([&] { return !s.confirming; }, "cleanup confirmation never closed");
            delay(180);
        };
        ask();
        snap(s.library, dir / L"actual-cleanup.png");
        script(s.library, L"document.querySelector('#cleanupDialog [autofocus]').click()");
        spin([&] { return !s.confirming; }, "cleanup cancel did not close");
        require(fs::exists(video) && fs::exists(image) && fs::exists(tail), "cancelled cleanup changed files");
        ask();
        editSaved(image, lookup(image).revision, SavedAction::pin);
        confirm();
        require(fs::exists(video) && fs::exists(tail) && fs::exists(image), "stale cleanup proceeded after pin");
        auto locked = CreateFileW(tail.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, 0, nullptr);
        require(locked != INVALID_HANDLE_VALUE, "could not simulate a file in use");
        ask();
        confirm();
        CloseHandle(locked);
        require(!fs::exists(video) &&
                    std::none_of(batch.begin(), batch.end(), [](auto& file) { return fs::exists(file); }) &&
                    fs::exists(tail) &&
                    script(s.library, L"document.getElementById('toast').textContent.includes('未能删除')") == true,
                "partial cleanup missed off-page files or hid a blocked file");
        ask();
        confirm();
        require(!fs::exists(tail) && fs::exists(legacy) && isDraft(draft) && lookup(image).life == Life::pinned &&
                    lookup(pinned).life == Life::pinned &&
                    script(s.library, L"document.getElementById('clearHistory').disabled") == true,
                "cleanup crossed protection boundary or left an unpinned file");
        doc["thumbnails"] = "real local PNG and MP4 decoded into small canvases";
        doc["cleanup"] = "34 unpinned, cancellation, changed set, off-page rows, partial failure, retry and "
                         "pin/draft/legacy protection";
        // Tear down just this synthetic fixture after verifying the protected files.
        discard(draft);
        for (auto& file : {legacy, pinned, image})
            editSaved(file, lookup(file).revision, SavedAction::erase);
    }
    static void test(const fs::path& dir, json& doc) {
        setTestRoot(dir / L"web-sandbox");
        const auto dev = data() / L"Updates/Development";
        fs::remove(dev / "enabled");
        // Keep storage tests' deliberately empty bindings out of the UI fixture.
        fs::remove(data() / L"shortcuts.json");
        fs::remove(data() / L"recognize-shortcut.json");
        Studio s;
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = Studio::dispatch;
        wc.lpszClassName = L"CueFrame.OffscreenTest";
        wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        RegisterClassExW(&wc);
        // Render only our own WebView2 on a non-activating window outside the virtual desktop.
        auto window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP,
                                      wc.lpszClassName, L"CueFrame QA", WS_POPUP, desktop().left - 2400,
                                      desktop().top - 2400, 424, 462, nullptr, nullptr, wc.hInstance, &s);
        require(window != nullptr, "test window creation failed");
        RECT frame{}, client{};
        GetWindowRect(window, &frame);
        GetClientRect(window, &client);
        doc["frame"] = {width(frame), height(frame)};
        doc["client"] = {width(client), height(client)};
        require(width(client) == width(frame) && height(client) == height(frame), "system chrome detected");
        s.ticket = token();
        writeFile(receipt(s.ticket), R"({"state":"pending"})");
        s.fitFrame();
        ShowWindow(window, SW_SHOWNOACTIVATE);
        s.launchWeb();
        spin([&]() { return s.webReady; }, "WebView2 failed to initialize", 12000);
        delay(200);
        require(s.composition && s.visual, "missing alpha-composited bubble");
        // The test registers just one short-lived shell icon. Only this
        // non-activating WebView changes size; no global input.
        s.installTray();
        SetTimer(window, 5, 1800, nullptr);
        NOTIFYICONIDENTIFIER icon{sizeof(icon)};
        icon.hWnd = window;
        icon.uID = InstanceGate::trayId;
        RECT iconRect{};
        auto hasIcon = [&]() { return SUCCEEDED(Shell_NotifyIconGetRect(&icon, &iconRect)); };
        spin([&] { return s.trayActive && s.trayV4 && hasIcon(); }, "shell icon missing");
        require(s.taskbarCreated != 0, "no Explorer restart handler");
        auto bubbleVisible = [&] {
            return s.webReady && IsWindowVisible(window) && !IsIconic(window) && !s.closing &&
                   (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST);
        };
        auto checkMenu = [&](const wchar_t* label, bool quitAllowed = true, bool observeAllowed = true) {
            auto menu = s.trayMenu();
            wchar_t first[80]{}, observe[80]{}, last[80]{};
            GetMenuStringW(menu, 0, first, 80, MF_BYPOSITION);
            GetMenuStringW(menu, 1, observe, 80, MF_BYPOSITION);
            GetMenuStringW(menu, 3, last, 80, MF_BYPOSITION);
            bool ok = GetMenuItemCount(menu) == 4 && GetMenuItemID(menu, 0) == UINT(Studio::TrayChoice::focus) &&
                      GetMenuItemID(menu, 1) == UINT(Studio::TrayChoice::observe) &&
                      wstring(observe) == L"拍摄 CueFrame" &&
                      GetMenuItemID(menu, 3) == UINT(Studio::TrayChoice::quit) && wstring(first) == label &&
                      wstring(last) == L"退出 CueFrame" &&
                      ((GetMenuState(menu, 1, MF_BYPOSITION) & MF_GRAYED) == 0) == observeAllowed &&
                      ((GetMenuState(menu, 3, MF_BYPOSITION) & MF_GRAYED) == 0) == quitAllowed;
            DestroyMenu(menu);
            require(ok, "tray menu lost exit or observation state or offered hiding the bubble");
        };
        checkMenu(L"找回气泡", true, true);
        require(script(s, LR"(!document.querySelector('#expandBtn,#compactBtn,#exitBtn') &&
            !document.getElementById('studio').getClientRects().length &&
            !!document.getElementById('bubbleSettings') && !!document.getElementById('bubbleBoard'))") == true,
                "unexpected home or missing direct tools");
        spin(bubbleVisible, "bubble not visible on startup");
        require(SendMessageW(window, InstanceGate::inspect, 0, 0) == InstanceGate::bubble && hasIcon(),
                "missing bubble or tray");
        delay(180);
        require(script(s, LR"(!document.getElementById('compactBtn') && document.body.classList.contains('mini') &&
                 !document.getElementById('bubble').hidden && document.querySelectorAll('#bubble button').length===5 &&
                 [...document.querySelectorAll('#bubble button,#drag')].every(b=>{let r=b.getBoundingClientRect();
                   return r.width>=15 && r.height>=25 && r.top>=0 && r.bottom<=innerHeight && r.left>=0 && r.right<=innerWidth &&
                     b.contains(document.elementFromPoint(r.left+r.width/2,r.top+r.height/2))}))") == true,
                "bubble commands missing, cropped or obscured");
        snap(s, dir / L"actual-bubble.png");
        auto original = s.update;
        s.update.phase = "checking";
        s.receiveUpdate({{"latest", "9.90.1"}});
        spin([&] { return s.update.width > gate::bubbleWidth; }, "update did not widen bubble");
        delay(160);
        require(bubbleVisible() && script(s, LR"(document.querySelectorAll('#bubble button').length===6 &&
             document.querySelector('#bubbleUpdate').getAttribute('aria-label').includes('9.90.1') &&
             [...document.querySelectorAll('#bubble button,#drag')].every(b=>{const r=b.getBoundingClientRect();
               return r.width>=15 && r.height>=25 && r.top>=0 && r.bottom<=innerHeight && r.left>=0 && r.right<=innerWidth &&
                 b.contains(document.elementFromPoint(r.left+r.width/2,r.top+r.height/2))}))") == true,
                "update controls clipped or inactive");
        snap(s, dir / L"actual-bubble-update.png");
        doc["updateWidth"] = s.update.width;
        s.testing = true;
        clickButton(s, L"#bubbleUpdate");
        spin([&] { return s.update.phase == "failed"; }, "active audition permitted update");
        require(!s.updateWorker.joinable() && !s.closing, "audition launched update worker");
        s.testing = false;
        s.update.phase = "fetching";
        s.waitingAck = true;
        s.receiveUpdate({{"staged", "must-not-start"}});
        require(s.update.phase == "failed" && s.update.error.find("当前操作") != string::npos && !s.closing,
                "update ignored pending receipt");
        s.waitingAck = false;
        s.bubbleTip.hide();
        s.update.phase = "fetching";
        s.receiveUpdate({{"latest", "0.1.0"}});
        spin([&] { return s.update.width == gate::bubbleWidth; }, "withdrawn offer remained visible");
        require(s.update.available.empty() && script(s, L"document.querySelectorAll('#bubble button').length") == 5,
                "withdrawn offer or downgrade left an update prompt");
        // The public check is not due. Exercise discovery and switching via the actual bubble.
        const auto localDigest = updates::sha256("fixture");
        writeFile(dev / (localDigest + ".zip"), "fixture");
        writeFile(dev / "latest.json", json{{"version", "9.90.2"}, {"sha256", localDigest}, {"size", 7}}.dump());
        writeFile(dev / "enabled", "1");
        s.update.automatic = false;
        s.pollUpdates();
        require(s.update.available.empty(), "local check ignored automatic preference");
        s.update.automatic = true;
        s.pollUpdates();
        spin([&] { return s.update.width > gate::bubbleWidth; }, "local offer waited for the public daily check");
        require(s.update.local.version == "9.90.2" && !s.updateWorker.joinable() &&
                    script(s, LR"(document.querySelectorAll('#bubbleUpdate').length===1 &&
                         document.querySelector('#bubbleUpdate').getAttribute('aria-label').includes('本地开发版 9.90.2'))") ==
                        true,
                "missing or duplicate local update button");
        clickButton(s, L"#bubbleUpdate");
        spin([&] { return s.update.phase == "failed"; }, "live panel did not guard local update");
        require(!s.updateWorker.joinable() && !s.closing, "attempted local install over the active panel");
        s.bubbleTip.hide();
        s.update.phase = "checking";
        s.receiveUpdate({{"error", "offline"}});
        require(s.update.phase == "available" && s.update.error.empty() &&
                    readJson(data() / "updates.json").value("available", "") == "",
                "offline local offer lost or persisted as a public update");
        s.update.phase = "checking";
        s.receiveUpdate({{"latest", "9.90.2"}});
        require(s.update.local.version.empty() && s.update.available == "9.90.2", "stable did not win a tie");
        s.update.phase = "checking";
        s.receiveUpdate({{"latest", "0.1.0"}});
        fs::remove(dev / "enabled");
        clickButton(s, L"#bubbleUpdate");
        spin([&] { return s.update.width == gate::bubbleWidth; }, "withdrawn local update persisted on click");
        require(!s.updateWorker.joinable() && s.update.available.empty(), "withdrawn local build was installed");
        // The worker must take bytes from disk even offline. A corrupt local package
        // fails before starting a child, leaving the original window usable.
        auto activeTicket = std::exchange(s.ticket, {});
        writeFile(dev / "enabled", "1");
        s.pollUpdates();
        spin([&] { return s.update.width > gate::bubbleWidth; }, "local channel did not reappear");
        writeFile(dev / (localDigest + ".zip"), "changed");
        clickButton(s, L"#bubbleUpdate");
        spin([&] { return s.update.phase == "failed"; }, "tampered ZIP did not fail locally");
        require(s.update.error.find("开发包校验失败") != string::npos && !s.updateProcess && !s.closing,
                "local update read the wrong source or launched a damaged package");
        s.ticket = std::move(activeTicket);
        fs::remove(dev / "enabled");
        s.bubbleTip.hide();
        s.pollUpdates();
        spin([&] { return s.update.width == gate::bubbleWidth; }, "disabled development channel left a stale offer");
        doc["localUpdate"] = true;
        s.update = original;
        s.saveUpdatePolicy();
        s.notifyUpdate();
        doc["updateProtection"] = true;
        require(bubbleVisible(), "bubble lost topmost after paint");
        SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        require(!bubbleVisible() && s.webReady && IsWindowVisible(window),
                "test could not demote the floating window");
        spin(bubbleVisible, "floating state did not recover after demotion");
        doc["minimize"] = "visible, interactive, topmost restored without activation";
        checkMenu(L"找回气泡");
        RECT strip{}, after{};
        GetWindowRect(window, &strip);
        // Exercise native DirectComposition hit testing without desktop input.
        auto point = script(s, LR"((()=>{const r=document.querySelector('#bubbleSettings').getBoundingClientRect();
            return [(r.x+r.width/2)*devicePixelRatio,(r.y+r.height/2)*devicePixelRatio]})())");
        auto xy = MAKELPARAM(int(point[0].get<double>()), int(point[1].get<double>()));
        SendMessageW(window, WM_MOUSEMOVE, 0, xy);
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, xy);
        SendMessageW(window, WM_LBUTTONUP, 0, xy);
        spin([&] { return s.prefs.ready && IsWindowVisible(s.prefs.hwnd); }, "settings failed from bubble", 12000);
        HWND settingsWindow = s.prefs.hwnd;
        GetWindowRect(window, &after);
        require(bubbleVisible() && EqualRect(&strip, &after) && settingsWindow != window &&
                    (GetWindowLongPtrW(settingsWindow, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) &&
                    script(s.prefs, L"!document.getElementById('prefs').hidden") == true,
                "settings replaced bubble");
        snap(s.prefs, dir / L"actual-settings.png");
        clickButton(s.prefs, L"#minBtn");
        spin([&] { return !IsWindowVisible(settingsWindow) && bubbleVisible(); }, "settings close lost bubble");
        clickButton(s, L"#bubbleSettings");
        spin([&] { return IsWindowVisible(settingsWindow); }, "settings did not reuse window");
        s.trayChoice(Studio::TrayChoice::history);
        spin([&] { return s.library.ready && IsWindowVisible(s.library.hwnd); }, "missing independent history",
             12000);
        require(s.prefs.hwnd == settingsWindow && IsWindowVisible(settingsWindow) &&
                    s.library.hwnd != settingsWindow && bubbleVisible() &&
                    SendMessageW(window, InstanceGate::inspect, 2, 0) ==
                        (InstanceGate::toolState | InstanceGate::linkState |
                         (s.owned[recognizeSlot] ? InstanceGate::linkBound : 0)),
                "tool lifetime or offscreen detection failed");
        SendMessageW(s.library.hwnd, WM_CLOSE, 0, 0);
        require(!IsWindowVisible(s.library.hwnd) && IsWindowVisible(settingsWindow) && bubbleVisible(),
                "closing history also closed settings");
        doc["tools"] = "independent settings, history and bubble, native pointer dispatch, reuse and close";
        s.receive({{"action", "quitDecision"}, {"confirmed", true}});
        SendMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0);
        SendMessageW(window, WM_CLOSE, 0, 0);
        require(bubbleVisible() && IsWindowVisible(settingsWindow), "ordinary close quit a tool");
        // Mimic Explorer losing just our icon and broadcasting its restart.
        NOTIFYICONDATAW removed{sizeof(removed)};
        removed.hWnd = window;
        removed.uID = icon.uID;
        require(Shell_NotifyIconW(NIM_DELETE, &removed), "fixture icon was not registered");
        SendMessageW(window, s.taskbarCreated, 0, 0);
        SendMessageW(window, s.taskbarCreated, 0, 0);
        require(s.trayActive && hasIcon() && bubbleVisible(), "shell restart lost the icon or the bubble");
        SendMessageW(window, Studio::trayMessage, 0, MAKELPARAM(NIN_SELECT, icon.uID));
        require(bubbleVisible() && IsWindowVisible(settingsWindow), "icon click did not restore the launcher");
        SendMessageW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        require(bubbleVisible(), "system minimize did not leave the bubble");
        SendMessageW(window, Studio::trayMessage, 0, MAKELPARAM(NIN_KEYSELECT, icon.uID));
        require(bubbleVisible() && IsWindowVisible(settingsWindow), "keyboard tray activation failed");
        s.removeTray();
        require(!hasIcon(), "icon remained after removal");
        doc["tray"] = "registered, bubble, shell recreation, mouse, keyboard, removed";
        doc["typefaces"] = script(
            s.prefs, LR"(Array.from(document.fonts).filter(f=>f.status==='loaded').map(f=>f.family+' '+f.weight))");
        doc["gate"] = script(
            s.prefs,
            LR"([getComputedStyle(document.body).getPropertyValue('--signal'),document.querySelectorAll('#prefs [role=radio]').length,document.querySelectorAll('[role=combobox]').length])");
        require(doc["gate"][0] == "#ff873e" && doc["gate"][1] == 7 && doc["gate"][2] == 3, "Gate controls missing");
        doc["gateEditors"] = script(s.prefs, LR"((()=>{
            const slider=document.querySelector('#gain [role=slider]');
            if(!slider || document.querySelector('[data-gate-kernel-error]'))return false;
            const read=()=>Number(slider.getAttribute('aria-valuenow'));
            const initial=read(), step=initial===30?-1:1;
            const move=d=>slider.dispatchEvent(new KeyboardEvent('keydown',
                {key:d>0?'ArrowRight':'ArrowLeft',bubbles:true,cancelable:true}));
            move(step);
            const changed=read();
            move(-step);
            return [initial,changed,read()];
        })())");
        auto& values = doc["gateEditors"];
        require(values.is_array() && values.size() == 3 && values[0] == values[2] &&
                    abs(values[0].get<int>() - values[1].get<int>()) == 1,
                "WebView2 Gate gain slider is inert");
        require(script(s.prefs, LR"(document.querySelectorAll('#prefTabs [aria-label=快捷键]').length===1 &&
                 document.querySelectorAll('#home [aria-label*=快捷键], #home [title*=快捷键]').length===0 &&
                 document.querySelector('#prefTabs [aria-label=快捷键]').getClientRects().length===1)") == true,
                "shortcut settings must only appear inside preferences");
        doc["buttons"] =
            script(s.prefs, LR"(Array.from(document.querySelectorAll("#home button"),b=>b.textContent.trim()))");
        script(
            s.prefs,
            LR"((()=>{window.waves=[];const REAL=window.Audio;window.Audio=function(url){const a=new REAL(url);a.muted=true;a.addEventListener('loadedmetadata',()=>waves.push(a.duration));return a};})())");
        // Inject a synthetic sound source into the same native mixer and playback controls.
        s.send({{"event", "devices"}, {"devices", json::array({json{{"name", "Sample"}, {"id", "sample"}}})}});
        s.fixture = std::make_unique<QuietSine>();
        delay(100);
        script(s.prefs, L"document.getElementById('checkMic').click()");
        require(!s.fixture, "the UI never started the test input");
        delay(1000);
        script(s.prefs, L"document.getElementById('checkMic').click()");
        delay(280);
        require(script(s.prefs, L"document.getElementById('comparison').hidden") == false, "comparison hidden");
        snap(s.prefs, dir / L"actual-audition.png");
        script(s.prefs, L"document.getElementById('rawPlay').click()");
        delay(220);
        script(s.prefs, L"document.getElementById('processedPlay').click()");
        delay(220);
        doc["wavSeconds"] = script(s.prefs, L"waves");
        require(doc["wavSeconds"].size() == 2 && doc["wavSeconds"][0].get<double>() > .9 &&
                    doc["wavSeconds"][1].get<double>() < 1.3,
                "WAV playback metadata missing");
        script(s.prefs, L"document.getElementById('dismissTest').click()");
        s.fixture = std::make_unique<QuietSine>();
        script(s.prefs, L"document.getElementById('checkMic').click()");
        delay(240);
        SendMessageW(window, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK, 0);
        delay(300);
        require(script(s.prefs, L"document.getElementById('comparison').hidden") == false,
                "a session lock did not finish the test recording");
        doc["auditionLock"] = true;
        script(s.prefs, L"document.getElementById('dismissTest').click()");
        s.fixture = std::make_unique<QuietSine>();
        script(s.prefs, L"document.getElementById('checkMic').click()");
        spin([&] { return s.testing; }, "synthetic audition missing");
        delay(280);
        script(s.prefs, L"document.getElementById('minBtn').click()");
        spin([&] { return bubbleVisible() && !s.testing; }, "bubble kept microphone audition running");
        s.openSettings();
        delay(150);
        require(script(s.prefs, L"!document.getElementById('comparison').hidden") == true,
                "minimize lost short audition");
        doc["auditionMinimize"] = true;
        script(s.prefs, L"document.getElementById('dismissTest').click()");
        script(s.prefs, L"document.querySelector('#prefTabs "
                        L"[aria-label=快捷键]').click()");
        snap(s.prefs, dir / L"actual-keys.png");
        require(script(s.prefs,
                       LR"(document.querySelector('#prefTabs [aria-label=快捷键]').getClientRects().length===1 &&
                    document.querySelectorAll('#keyTab .key-row').length===7)") == true,
                "shortcut preferences not reachable");
        script(s.prefs, LR"(document.querySelectorAll('#idleKeys button[aria-pressed]')[1].click())");
        delay(80);
        script(
            s.prefs,
            LR"(document.querySelectorAll('#idleKeys button[aria-pressed]')[1].dispatchEvent(new KeyboardEvent('keydown',
                  {key:'F23', keyCode:134, ctrlKey:true, altKey:true, shiftKey:true, bubbles:true})))");
        spin([&]() { return s.owned[1] && s.bindings[1].vk == VK_F23; }, "launcher key not bound");
        delay(100);
        script(s.prefs, LR"(document.querySelector('#idleKeys button[aria-pressed]').click())");
        spin([&]() { return !s.owned[1]; }, "shortcut still active while editing");
        script(
            s.prefs,
            LR"(document.querySelector('#idleKeys button[aria-pressed]').dispatchEvent(new KeyboardEvent('keydown',{key:'Escape', bubbles:true})))");
        spin([&]() { return s.owned[1]; }, "Escape did not restore the launcher key");
        delay(100);
        // Add a second native window on the same desktop, without sharing
        // any actual user preferences or recording source.
        Studio peer;
        HWND other =
            CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"Other QA", WS_POPUP,
                            desktop().left - 2400, desktop().top - 2400, 1, 1, nullptr, nullptr, wc.hInstance, &peer);
        require(other != nullptr, "second key owner unavailable");
        peer.routeKeys(Studio::KeyMode::normal);
        require(!s.owned[1] && peer.owned[1], "launcher did not take sole ownership");
        delay(80);
        require(script(s.prefs, LR"(document.querySelector('#videoKey').textContent)") == "MP4",
                "a linked panel advertised the launcher's key");
        script(s.prefs, LR"(document.querySelector('#idleKeys button[aria-pressed]').click())");
        spin([&]() { return !peer.owned[1]; }, "key editor did not suspend the other window");
        script(
            s.prefs,
            LR"(document.querySelector('#idleKeys button[aria-pressed]').dispatchEvent(new KeyboardEvent('keydown',{key:'Escape', bubbles:true})))");
        spin([&]() { return peer.owned[1]; }, "the other window did not recover on Escape");
        s.routeKeys(Studio::KeyMode::capturing);
        require(!peer.owned[1], "capture did not suspend another launcher");
        s.routeKeys(Studio::KeyMode::normal);
        require(peer.owned[1], "completion did not return key ownership");
        peer.routeKeys(Studio::KeyMode::offline);
        require(s.owned[1], "remaining panel did not resume its key");
        peer.ticket = token();
        peer.routeKeys(Studio::KeyMode::normal);
        require(!s.owned[1] && !peer.owned[1], "ambiguous launch picked one conversation");
        peer.routeKeys(Studio::KeyMode::offline);
        DestroyWindow(other);
        require(s.owned[1], "single linked panel failed to recover");
        doc["multiWindowKeys"] = "local priority, edit/capture suspension and ambiguous panels passed";
        delay(120);
        script(s.prefs, LR"(document.querySelectorAll('#idleKeys [aria-label=清除快捷键]')[1].click())");
        spin([&]() { return !s.owned[1] && !s.bindings[1].vk; }, "launcher key was not cleared");
        doc["shortcuts"] = "single settings entry, disabled while editing, restored on Escape, cleared";
        SendMessageW(s.prefs.hwnd, WM_CLOSE, 0, 0);
        require(bubbleVisible() && !IsWindowVisible(s.prefs.hwnd), "settings close did not preserve bubble");
        GetWindowRect(s.library.hwnd, &frame);
        auto movie = readJson(dir / L"sync.json").at("file").get<string>();
        auto draft = clipName(true);
        fs::copy_file(wide(movie), draft);
        // Check the same review surface for all three dispositions. A normal
        // clip must also clear a diagnostic left by its predecessor.
        s.display(draft, {{"warning", "fixture device error"}, {"skipped", 4}});
        delay(230);
        require(script(s.library, LR"(!document.querySelector('#reviewNote').hidden &&
             document.querySelector('#reviewNote.fault')?.textContent==='fixture device error' &&
             document.querySelector('#notice').hidden)") == true,
                "missing or duplicate device warning");
        s.display(draft, {{"warning", ""}, {"skipped", 2}});
        delay(230);
        require(script(s.library, LR"(!document.querySelector('#reviewNote').hidden &&
             !document.querySelector('#reviewNote.fault') && document.querySelector('#reviewNote').textContent==='跳过 2 帧')") ==
                    true,
                "skip count should be neutral");
        s.display(draft, {{"targetClosed", true}, {"warning", ""}});
        delay(230);
        require(
            script(s.library,
                   LR"(!document.querySelector('#reviewNote').hidden && document.querySelector('#notice').hidden &&
             !document.querySelector('#reviewNote.fault') && document.querySelector('#reviewNote').textContent==='目标窗口已关闭，录制结束')") ==
                true,
            "closing the recorded window produced an error");
        s.display(draft, {{"heard", false}, {"warning", ""}, {"skipped", 0}});
        delay(1250);
        require(script(s.library, LR"(document.querySelector('#reviewNote').hidden &&
             document.querySelector('#notice').hidden && !document.querySelector('#reviewNote').textContent)") ==
                    true,
                "a silent recording kept a warning");
        doc["reviewNotices"] = true;
        doc["video"] = script(
            s.library,
            LR"((()=>{const v=document.querySelector("video"); return v?[v.readyState,v.videoWidth,v.videoHeight,v.duration,v.error?.message||""]:[]})())");
        snap(s.library, dir / L"actual-video.png");
        require(
            script(
                s.library,
                LR"(!!document.querySelector('#transport [role=slider]') && !document.querySelector('#transport').hidden)") ==
                true,
            "preview transport is missing");
        require(doc["video"].at(1) == 960, "MP4 video unavailable");
        require(
            script(
                s.library,
                LR"(document.documentElement.scrollWidth<=innerWidth && document.documentElement.scrollHeight<=innerHeight && document.getElementById("deliver").getBoundingClientRect().bottom<=innerHeight)") ==
                true,
            "preview actions overflow the window");
        script(
            s.library,
            LR"(document.querySelector('video').muted=true;document.querySelector('#transport [aria-label=播放]').click())");
        delay(355);
        require(
            script(s.library,
                   LR"(!document.querySelector('video').paused && document.querySelector('video').currentTime>0)") ==
                true,
            "preview playback failed");
        SendMessageW(s.library.hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        spin(bubbleVisible, "playing video prevented minimize");
        delay(180);
        require(
            script(s.library,
                   LR"(document.querySelector('video').paused && document.querySelector('video').currentTime>0)") ==
                    true &&
                s.current == draft && fs::exists(draft),
            "minimize did not pause and preserve the preview");
        s.openLibrary(true);
        script(s.library, LR"(document.querySelector('#transport [aria-label=播放]').click())");
        delay(210);
        require(script(s.library, LR"(!document.querySelector('video').paused)") == true,
                "preview did not resume on demand");
        doc["previewMinimize"] = true;
        script(
            s.library,
            LR"(document.querySelector('#transport [aria-label=暂停]').click();document.querySelector('#transport [role=slider]').dispatchEvent(new KeyboardEvent('keydown',{key:'End',bubbles:true})))");
        delay(150);
        require(
            script(
                s.library,
                LR"(document.querySelector('video').paused && document.querySelector('video').currentTime>11.9)") ==
                true,
            "preview seek failed");
        clickButton(s.library, L"#transport [aria-label=全屏]");
        delay(420);
        doc["fullscreen"] = script(
            s.library,
            LR"([document.body.classList.contains('watching'),innerWidth,innerHeight,document.querySelector('#notice').textContent])");
        require(s.library.fullscreen && doc["fullscreen"][0] == true, "WebView2 did not enter fullscreen");
        RECT fullBounds{};
        GetWindowRect(s.library.hwnd, &fullBounds);
        require(width(fullBounds) == 1280 && height(fullBounds) == 720, "host did not enlarge");
        require(
            script(
                s.library,
                LR"(document.querySelector('#viewer').getBoundingClientRect().height===innerHeight && !document.querySelector('#titlebar').getClientRects().length)") ==
                true,
            "fullscreen controls overlap");
        script(s.library, LR"(document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true})))");
        delay(350);
        RECT restored{};
        GetWindowRect(s.library.hwnd, &restored);
        require(!s.library.fullscreen && EqualRect(&restored, &frame), "host did not restore");
        script(s.library, L"document.getElementById('pinBtn').click()");
        delay(430);
        doc["pinned"] = lookup(s.current).life == Life::pinned;
        require(doc["pinned"].get<bool>(), "pinning a WebView2 clip failed");
        script(s.library, L"document.getElementById('pinBtn').click()");
        delay(350);
        require(lookup(s.current).life == Life::expiring, "unpinning in WebView2 failed");
        script(s.library, L"document.getElementById('deliver').click()");
        delay(350);
        auto state = readJson(receipt(s.ticket));
        require(state.value("state", "") == "selected", "draft delivery not requested");
        auto saved = s.current;
        SendMessageW(s.library.hwnd, WM_CLOSE, 0, 0);
        checkMenu(L"找回气泡", false, false);
        s.trayChoice(Studio::TrayChoice::quit);
        require(bubbleVisible() && s.waitingAck && s.current == saved, "close or quit disturbed a pending delivery");
        s.openLibrary(true);
        require(IsWindowVisible(s.library.hwnd), "could not restore pending delivery");
        s.openSettings({{"tab", "audioTab"}});
        delay(100);
        s.fixture = std::make_unique<QuietSine>();
        clickButton(s.prefs, L"#checkMic");
        spin([&] { return s.testing; }, "pending receipt blocked the separate audio tester");
        delay(270);
        clickButton(s.prefs, L"#checkMic");
        spin([&] { return !s.testing; }, "short audition stuck during delivery");
        require(s.waitingAck && s.current == saved && bubbleVisible(), "settings interfered with pending receipt");
        SendMessageW(s.prefs.hwnd, WM_CLOSE, 0, 0);
        doc["independentAudition"] = true;
        s.receive({{"action", "open"}, {"name", "replaced.png"}});
        require(s.current == saved, "awaiting acknowledgment accepted a new selection");
        writeFile(receipt(s.ticket), json{{"state", "delivered"}, {"name", "wrong.mp4"}}.dump());
        s.syncTicket();
        require(!s.draftDone, "stale acknowledgment accepted");
        state["state"] = "delivered";
        writeFile(receipt(s.ticket), state.dump());
        s.syncTicket();
        require(s.draftDone, "matching acknowledgment was not accepted");
        doc["receipt"] = true;
        auto shot = clipName(false);
        fs::copy_file(dir / L"select.png", shot);
        s.display(shot);
        delay(300);
        snap(s.library, dir / L"actual-shot.png");
        script(s.library, L"document.getElementById('discardBtn').click()");
        delay(350);
        require(!fs::exists(shot), "PNG not discarded");
        doc["discard"] = true;
        auto draft2 = clipName(true);
        fs::copy_file(wide(movie), draft2);
        s.display(draft2);
        delay(320);
        SendMessageW(s.library.hwnd, WM_CLOSE, 0, 0);
        spin(bubbleVisible, "close with unsaved work lost the bubble");
        require(s.current == draft2 && fs::exists(draft2) &&
                    script(s.library, L"!document.querySelector('dialog[open]')") == true,
                "ordinary close discarded work or prompted to save");
        checkMenu(L"找回气泡", true, false);
        s.trayChoice(Studio::TrayChoice::quit);
        delay(150);
        require(IsWindowVisible(s.library.hwnd) && s.quitPending &&
                    script(s.library, L"document.getElementById('decision').open") == true,
                "tray quit skipped draft protection");
        script(s.library, L"document.getElementById('decision').close('')");
        spin([&] { return !s.quitPending; }, "cancel did not withdraw quit request");
        require(!s.closing && fs::exists(draft2), "cancel exited or lost draft");
        script(s.library, L"document.getElementById('backBtn').click()");
        delay(120);
        require(script(s.library, L"document.getElementById('decision').open") == true,
                "uncommitted video was not protected");
        script(s.library,
               L"Array.from(document.querySelectorAll('#decision button')).find(b=>b.textContent==='丢弃').click()");
        delay(360);
        require(!fs::exists(draft2), "video not discarded");
        doc["dialog"] = true;
        // Mirror the original unindexed saved item, using a synthetic MP4.
        auto old = clips() / (L"CueFrame-20991231-235959-" + wide(token().substr(0, 8)) + L".mp4");
        fs::copy_file(wide(movie), old);
        require(lookup(old).life == Life::unmanaged, "history setup failed");
        auto link = token();
        auto localMic = s.config.mic;
        auto temporary = s.config.serialize();
        temporary["mic"] = !localMic;
        writeFile(receipt(link), json{{"state", "pending"}, {"mode", "history"}, {"settings", temporary}}.dump());
        COPYDATASTRUCT activation{InstanceGate::activate, DWORD(link.size()), link.data()};
        require(SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&activation)) == TRUE,
                "idle window refused another panel");
        delay(330);
        require(s.config.mic == localMic && !s.launchConfig, "a history handoff changed local audio preferences");
        require(s.ticket == link && !s.draftDone && !s.waitingAck && s.current.empty(),
                "new panel inherited the previous clip");
        auto selectRow =
            L"window.testRow=()=>Array.from(document.querySelectorAll('[data-name]')).find(x=>x.dataset.name=='" +
            old.filename().wstring() + L"'); !!window.testRow()";
        require(script(s.library, selectRow.c_str()) == true, "real history row unavailable");
        script(s.library, L"testRow().querySelector('.history-pin').click()");
        spin([&]() { return lookup(old).life == Life::expiring; }, "unpin from history failed");
        delay(140);
        require(s.current.empty(), "history action opened a preview");
        script(s.library, L"testRow().querySelector('.history-pin').click()");
        spin([&]() { return lookup(old).life == Life::pinned; }, "pin from history failed");
        delay(140);
        script(s.library, L"testRow().querySelector('.history-remove').click()");
        spin([&]() { return s.confirming; }, "delete was not confirmed");
        checkMenu(L"找回气泡", false, false);
        auto conflict = token();
        writeFile(receipt(conflict), R"({"state":"pending","mode":"home"})");
        require(!s.activate(conflict) && s.ticket == link && fs::exists(old), "delete intercepted by another panel");
        script(s.library, L"document.querySelector('#deleteDialog button[autofocus]').click()");
        spin([&]() { return !s.confirming; }, "delete confirmation did not close");
        require(fs::exists(old) && s.current.empty(), "cancel deleted a recording");
        script(s.library, L"testRow().querySelector('.history-remove').click()");
        spin([&] { return s.confirming; }, "delete confirmation not present");
        SendMessageW(s.library.hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        spin([&] { return bubbleVisible() && !s.confirming; }, "delete dialog covered the bubble");
        spin([&] { return script(s.library, L"!document.querySelector('dialog[open]')") == true; },
             "closing history did not dismiss deletion confirmation");
        require(fs::exists(old) && !IsWindowVisible(s.library.hwnd), "history close did not safely cancel deletion");
        s.openLibrary(true);
        delay(120);
        script(s.library, L"testRow().querySelector('.history-open').click()");
        spin([&]() { return s.current == old; }, "main row no longer previews");
        delay(400);
        script(s.library, L"document.getElementById('backBtn').click()");
        delay(250);
        require(script(s.library, L"!document.getElementById('history').hidden") == true, "back missed the list");
        script(s.library,
               L"testRow().querySelector('.history-remove').click();Array.from(document.querySelectorAll('#"
               L"deleteDialog button')).find(b=>b.textContent==='永久删除').click()");
        spin([&]() { return !fs::exists(old); }, "history delete did not release MP4");
        spin([&] { return !s.confirming; }, "history deletion left the tray exit blocked");
        delay(160);
        require(script(s.library, L"!testRow()") == true && s.current.empty() && fs::exists(saved),
                "history stale or unrelated clip removed");
        doc["history"] = "pin, unpin, cancel, preview, back and removal from WebView2 passed";
        doc["activation"] = "new panel isolated; confirmation protected";
        editSaved(saved, lookup(saved).revision, SavedAction::pin);
        checkCleanup(s, dir, wide(movie), doc);
        require(lookup(saved).life == Life::pinned, "pinned recording disappeared");
        editSaved(saved, lookup(saved).revision, SavedAction::erase);
        s.installTray();
        spin(hasIcon, "tray was not restored for exit");
        SendMessageW(s.library.hwnd, WM_CLOSE, 0, 0);
        spin(bubbleVisible, "final panel close lost bubble");
        checkMenu(L"找回气泡");
        s.trayChoice(Studio::TrayChoice::quit);
        require(s.closing && !s.quitPending, "tray exit refused an idle bubble");
        spin([&] { return !IsWindow(window); }, "tray exit did not destroy the window");
        require(!hasIcon() && !s.trayActive && s.closing, "tray exit left the icon");
        doc["exit"] = "tray only, draft cancellation protected, pending delivery protected";
    }
};
} // namespace cf

#include "studio.h"
#include "gate_tokens.h"
#include "board_store.h"
#include "version.h"
#include "plugin.h"
#include "controls.h"
#include "instance.h"
#include <shlwapi.h>
#include <wtsapi32.h>
namespace cf {
using Microsoft::WRL::Callback;
static constexpr UINT packet = WM_APP + 26, completed = WM_APP + 27;
static constexpr UINT refreshMessage = WM_APP + 29, restoreBubble = WM_APP + 37;
static constexpr UINT observerDone = WM_APP + 38;
#ifdef CUEFRAME_CHECKS
static constexpr auto keyMarker = L"CueFrame.Test.Keys.1";
#else
static constexpr auto keyMarker = L"CueFrame.Studio.Keys.1";
#endif
static constexpr ULONG_PTR localWindow = 1, linkedWindow = 2, suspended = 4, capturing = 8;
struct KeyPeers {
    HWND self;
    vector<HWND> windows;
    ULONG_PTR flags = 0;
};
static KeyPeers keyPeers(HWND self) {
    KeyPeers out{self, {}};
    EnumWindows(
        [](HWND h, LPARAM arg) -> BOOL {
            auto& peers = *reinterpret_cast<KeyPeers*>(arg);
            auto flags = reinterpret_cast<ULONG_PTR>(GetPropW(h, keyMarker));
            if (h != peers.self && flags) {
                peers.windows.push_back(h);
                peers.flags |= flags;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));
    return out;
}
static constexpr wchar_t appUrl[] = L"https://studio.cueframe.invalid/Index.html";
static void appendReason(string& reason, const string& extra) {
    if (extra.empty())
        return;
    if (!reason.empty())
        reason += " · ";
    reason += extra;
}
void Studio::deliver(ICoreWebView2* view, const json& j) {
    if (view)
        view->PostWebMessageAsJson(wide(j.dump(-1, ' ', false, json::error_handler_t::replace)).c_str());
}
void Studio::sendBoard(const json& j) {
    deliver(canvas.web.Get(), j);
}
void Studio::send(const json& j) {
#ifdef CUEFRAME_CHECKS
    if (sent)
        sent(j);
#endif
    const auto event = j.value("event", "");
    if (event == "board")
        return sendBoard(j);
    if (event == "update" || event == "bindings" || event == "devices" || event == "preferences") {
        deliver(web.Get(), j);
        if (prefs.ready)
            deliver(prefs.web.Get(), j);
        if ((event == "preferences" || event == "devices") && library.ready)
            deliver(library.web.Get(), j);
    } else if (event == "shortcut" || event == "copied" || event == "recognizing") {
        deliver(web.Get(), j);
    } else if (event == "days" || event == "audition" || event == "meter" || event == "level") {
        deliver(prefs.web.Get(), j);
    } else if (library.ready) {
        deliver(library.web.Get(), j);
    } else if (event == "preview") {
        pendingPreview = j;
    }
}
void Studio::post(json j) {
    std::lock_guard guard(inboxLock);
    inbox.emplace_back(std::move(j));
    PostMessageW(hwnd, packet, 0, 0);
}
void Studio::error(const string& e) {
    if (webReady)
        hint(e);
    else
        MessageBoxW(hwnd, wide(e).c_str(), L"CueFrame", MB_ICONWARNING);
}
void Studio::setupFailure(const string& e) {
    MessageBoxW(hwnd, wide(e).c_str(), L"CueFrame · 需要 Windows 运行组件", MB_ICONERROR);
    PostMessageW(hwnd, exitNow, 0, 0);
}
void Studio::save() {
    LocalGuard guard(L"Local\\CueFrame.Preferences.1");
    writeFile(data() / L"settings.json", config.serialize().dump(2));
}
std::unique_ptr<Overlay> Studio::makeOverlay() {
    // Re-registering the same private font after each picker closed caused
    // missing/mismatched glyphs on repeated captures. Load once per studio.
    if (!captureFonts)
        captureFonts.emplace();
    auto picker = std::make_unique<Overlay>(*captureFonts);
#ifdef CUEFRAME_CHECKS
    if (seedPicker)
        seedPicker(*picker);
#endif
    return picker;
}
void Studio::suspendCaptureTools() {
    bubbleTip.reset();
    ShowWindow(hwnd, SW_HIDE);
    if (controller)
        controller->put_IsVisible(FALSE);
    // An ordinary capture can include a visible board. The explicit
    // "capture to board" command reveals the workspace behind it instead.
    for (auto* tool : {&prefs, &library, &canvas}) {
        if (tool == &canvas && !desk.capture)
            continue;
        if (tool->ready && tool->wanted) {
            deliver(tool->web.Get(), {{"event", "hideTool"}});
            ShowWindow(tool->hwnd, SW_HIDE);
            tool->controller->put_IsVisible(FALSE);
        }
    }
}
void Studio::restoreCaptureTools() {
    placeBubble();
    for (auto* tool : {&prefs, &library}) {
        if (tool->wanted && tool->ready) {
            tool->controller->put_IsVisible(TRUE);
            ShowWindow(tool->hwnd, SW_SHOWNOACTIVATE);
        }
    }
}
void Studio::start(bool record, bool toBoard, const Settings* once) {
    if (overlay || (observer && observer->selecting()))
        return;
    if (waitingAck || isDraft(current) || confirming) {
        openLibrary(true);
        return;
    }
    if (testing || keyMode == KeyMode::editing) {
        presentTool(prefs);
        hint("请先完成试听或快捷键编辑");
        return;
    }
    if (protectTool() || desk.loading) {
        hint("工具正在加载，请稍后再试");
        return;
    }
    if (keyPeers(hwnd).flags & capturing)
        throw std::runtime_error("请先完成另一窗口中的采集");
    recognition.request_stop();
    desk.capture = toBoard && desk.active;
    if (desk.capture)
        send({{"event", "board"}, {"what", "capturing"}});
    audition.stop();
    routeKeys(KeyMode::capturing);
    suspendCaptureTools();
    if (observer)
        observer->showObserver(false);
    try {
        overlay = makeOverlay();
        overlay->excludeObserver(observer.get());
        overlay->begin(record, once ? *once : config, [this](Result r) {
            result = std::move(r);
            PostMessageW(hwnd, completed, 0, 0);
        });
    } catch (const std::exception& e) {
        result = Result{{}, e.what()};
        PostMessageW(hwnd, completed, 0, 0);
    }
    if (observer)
        observer->showObserver(true, overlay.get());
}
bool Studio::canStartObserver() const {
    return !observer && webReady && canSwitch() && !updateProcess;
}

void Studio::startObserver() {
    if (!canStartObserver())
        return;
    bubbleTip.reset();
    auto picker = makeOverlay();
    picker->observe(
        hwnd, config, [this](const fs::path& path) { copyObserved(path); },
        [this](Result r) {
            observed = std::move(r);
            PostMessageW(hwnd, observerDone, 0, 0);
        });
    observer = std::move(picker);
}
Studio::Delivery Studio::saveAndCopy(const fs::path& file, bool announceHistory) {
    // Save once before publishing the stable path, so a copy failure cannot
    // trigger a second move or lose the fact that the file entered history.
    Delivery delivery{file};
    try {
        delivery.path = keep(file, false);
        delivery.saved = true;
    } catch (const std::exception& e) {
        delivery.error = e.what();
        return delivery;
    }
    if (announceHistory)
        send({{"event", "historyChanged"}});
    try {
        clipboard.copy(hwnd, delivery.path);
    } catch (const std::exception& e) {
        delivery.error = e.what();
    }
    return delivery;
}
void Studio::copyObserved(const fs::path& file) {
    // This side channel never resolves an open panel, consumes its draft,
    // collapses the launcher or changes which shortcuts the user is testing.
    auto delivery = saveAndCopy(file, true);
    // Only a post-save copy failure may claim the capture is already in history.
    if (!delivery.saved)
        throw std::runtime_error(delivery.error);
    if (!delivery.error.empty())
        throw std::runtime_error("复制失败，旁拍已保存到历史：" + delivery.error);
}
void Studio::endObserver() {
    if (!observed)
        return;
    if (overlay)
        overlay->excludeObserver(nullptr);
    observer.reset();
    auto r = std::move(*observed);
    observed.reset();
    if (!r.path.empty()) {
        try {
            copyObserved(r.path);
        } catch (const std::exception& e) {
            appendReason(r.error, e.what());
        }
    }
    if (!r.error.empty()) {
#ifdef CUEFRAME_CHECKS
        if (observerNotice) {
            observerNotice(r.error);
            return;
        }
#endif
        NOTIFYICONDATAW n{sizeof(n)};
        n.hWnd = hwnd;
        n.uID = InstanceGate::trayId;
        n.uFlags = NIF_INFO;
        n.dwInfoFlags = NIIF_WARNING | NIIF_NOSOUND;
        wcscpy_s(n.szInfoTitle, L"CueFrame · 旁拍");
        wcsncpy_s(n.szInfo, wide(r.error).c_str(), _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &n);
    }
}
void Studio::display(const fs::path& p, json info) {
    if (!isClip(p) && !isDraft(p))
        throw std::runtime_error("素材不可用，可能已被移动");
    current = p;
    openLibrary(true);
    json j = clipInfo(p);
    j["event"] = "preview";
    info.erase("file");
    j["details"] = std::move(info);
    send(j);
}
void Studio::history(const string& changed) {
    if (isDraft(current))
        return;
    if (changed.empty())
        cleanExpired();
    auto snapshot = desktopHistory();
    snapshot["event"] = "history";
    snapshot["changed"] = changed;
    snapshot["days"] = retentionDays();
    send(snapshot);
}
void Studio::completeCopy() {
    // A clipboard capture never authorizes sending media to a panel. Finish the
    // outstanding request without publishing a filename, prompt or selection.
    if (!ticket.empty()) {
        if (!draftDone) {
            try {
                closePanel(ticket);
            } catch (...) {
                // The data is already on the clipboard. Do not trigger another copy.
            }
        }
        KillTimer(hwnd, 3);
        ticket.clear();
        launchConfig.reset();
        draftDone = false;
        readyName.clear();
        SetWindowTextW(hwnd, L"CueFrame");
        if (library.ready)
            deliver(library.web.Get(), {{"event", "detached"}, {"quiet", true}});
    }
    if (!library.wanted)
        current.clear();
    ensureFloating();
    send({{"event", "copied"}});
    send({{"event", "historyChanged"}});
    routeKeys(KeyMode::normal);
}
void Studio::endCapture() {
    overlay.reset();
    if (observer)
        observer->showObserver(true);
    restoreCaptureTools();
    if (std::exchange(desk.capture, false)) {
        returnToBoard();
        return;
    }
    auto done = std::exchange(result, std::nullopt);
    if (done && !done->path.empty()) {
        auto delivery = saveAndCopy(done->path, false);
        appendReason(done->error, delivery.error);
        if (done->error.empty()) {
            completeCopy();
            return;
        }
        done->detail["warning"] = done->error;
        routeKeys(KeyMode::normal);
        display(delivery.path, done->detail);
        return;
    }
    routeKeys(KeyMode::normal);
    if (done && !done->error.empty())
        error(done->error);
}

void Studio::initialize(ICoreWebView2* view, const char* role, const string& launch) {
    json list = json::array();
    if (view != canvas.web.Get()) {
        try {
            list = devices();
        } catch (...) {
        }
    }
    deliver(view, {{"event", "init"},
                   {"surface", role},
                   {"settings", config.serialize()},
                   {"version", CUEFRAME_VERSION},
                   {"localFonts", fs::is_regular_file(root() / L"ui/fonts/index.css")},
                   {"devices", list},
                   {"link", view == prefs.web.Get() || view == canvas.web.Get() ? "" : ticket},
                   {"mode", launch},
                   {"launchSettings", launch != "home" && launchConfig ? launchConfig->serialize() : json(nullptr)},
                   {"keys", shortcuts(bindings)},
                   {"days", retentionDays()}});
}
void Studio::receiveWeb(ToolWindow* tool, const json& j, ICoreWebView2WebMessageReceivedEventArgs* args) {
    if (closing)
        return;
    auto action = j.value("action", "");
    if (action == "ready" && tool)
        return toolReady(*tool);
    if (action == "board") {
        if (tool == &canvas || j.value("op", "") == "show")
            boardWebMessage(j, args);
        return;
    }
    if (tool) {
        if (action == "recognize")
            return; // Only the bubble button and the local hotkey may read the clipboard.
        HWND h = tool->hwnd;
        if (action == "drag") {
            if (!tool->fullscreen) {
                ReleaseCapture();
                PostMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, GetMessagePos());
            }
            return;
        }
        if (action == "maximize" && tool == &canvas && !tool->fullscreen) {
            ShowWindow(h, IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE);
            return;
        }
        if (action == "minimize")
            return closeTool(*tool);
    }
    receive(j);
}
void Studio::receive(const json& j) {
    string action = j.value("action", "");
    if (action == "board" && !closing) {
        receiveBoard(j);
        return;
    }
    if (!closing && overlay && overlay->parked() && action == "selectionChoice") {
        if (selectionOpenedLibrary)
            concealTool(library);
        if (j.value("discard", false))
            overlay->requestClose();
        else {
            try {
                overlay->resume();
                suspendCaptureTools();
            } catch (const std::exception& e) {
                overlay->park();
                placeBubble();
                openLibrary(true);
                error(e.what());
                send({{"event", "selectionPending"}});
            }
        }
        return;
    }
    if (closing)
        return;
    const bool mutateHistory = action == "historyPin" || action == "historyDelete" || action == "historyClean";
    if (mutateHistory && (overlay || !library.wanted || waitingAck || isDraft(current))) {
        confirming = false;
        send({{"event", "historyCancelled"}});
        return;
    }
    // A pending delivery protects its particular media, not the unrelated
    // audio or shortcut controls in the separate settings window.
    if (waitingAck && (action == "open" || action == "history" || action == "keep" || action == "discard" ||
                       action == "pin" || action == "deliver"))
        return;
    if (overlay) {
        if (overlay->parked() && (action == "capture" || action == "openSettings"))
            presentTool(library);
        return;
    }
    if (action == "recognize")
        return recognizeClipboard();
    if (action == "openSettings")
        return openSettings(j);
    if (action == "openHistory")
        return openLibrary();
    if (action == "bubbleMenu") {
        PostMessageW(hwnd, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd), GetMessagePos());
        return;
    }
    if (action == "bubbleSize") {
        int w = j.value("width", 0);
        if (w >= gate::bubbleWidth && w <= int(gate::bubbleWidth + gate::button + gate::gap) &&
            w != max(gate::bubbleWidth, update.width)) {
            update.width = w;
            placeBubble();
        }
        return;
    }
    if (action == "checkUpdate" || action == "installUpdate") {
        requestUpdate(action == "installUpdate");
        return;
    }
    if (action == "automaticUpdates") {
        update.automatic = j.at("value").get<bool>();
        saveUpdatePolicy();
        notifyUpdate();
        if (update.automatic)
            pollUpdates();
        return;
    }
    if (action == "releaseNotes") {
        ShellExecuteW(nullptr, L"open", L"https://github.com/EmberVers/CueFrame/releases/latest", nullptr, nullptr,
                      SW_SHOWNORMAL);
        return;
    }
    if (action == "bubbleTip") {
        if (GetTickCount64() < feedbackUntil)
            return;
        KillTimer(hwnd, updateHintTimer);
        bubbleTip.hide();
        if (!j.contains("label") || !IsWindowVisible(hwnd) || IsIconic(hwnd))
            return;
        auto label = j.at("label").get<string>();
        const auto anchor = j.value("anchor", 0.5);
        if (label.empty() || label.size() > 96 || !(anchor >= 0 && anchor <= 1))
            return;
        RECT strip{};
        if (GetWindowRect(hwnd, &strip)) {
            bubbleTip.attach(hwnd);
            bubbleTip.show(wide(label), strip, strip.left + int(std::round(anchor * width(strip))));
        }
        return;
    }
    if (action == "fullscreen") {
        const bool value = j.value("value", false);
        if (!value || (current.extension() == L".mp4" && !testing && !confirming))
            fitToolVideo(library, value);
        return;
    }
    if (action == "quitDecision") {
        if (std::exchange(quitPending, false) && j.value("confirmed", false) && !isDraft(current) && !waitingAck &&
            !confirming)
            quitFromTray();
        return;
    }
    if (action == "ready") {
        webReady = true;
        initialize(web.Get(), "bubble", mode == "shot" || mode == "video" ? mode : "home");
        initUpdates();
        routeKeys(KeyMode::normal);
        placeBubble();
        if (library.ready && !ticket.empty()) {
            initialize(library.web.Get(), "history");
            if (library.wanted && mode != "history")
                deliver(library.web.Get(), {{"event", "showTool"}});
        }
        if (mode == "settings")
            openSettings();
        else if (mode == "history")
            openLibrary();
        mode = "home";
        openRequested();
    } else if (action == "confirming") {
        confirming = library.wanted && j.value("value", false);
    } else if (action == "listenKeys") {
        routeKeys(j.value("value", false) ? KeyMode::editing : KeyMode::normal);
    } else if (action == "updateKey") {
        routeKeys(KeyMode::editing);
        try {
            updateBinding(hwnd, bindings, j.at("slot").get<int>(),
                          {j.at("mods").get<UINT>(), j.at("vk").get<UINT>()});
        } catch (...) {
            routeKeys(KeyMode::normal);
            throw;
        }
        routeKeys(KeyMode::normal);
    } else if (action == "days") {
        retentionDays(j.at("days").get<int>());
        send({{"event", "days"}, {"value", retentionDays()}});
    } else if (action == "capture") {
        // The always-open bubble can lag a setting change by a posted
        // message. Capture uses the authoritative native settings.
        const auto launch = j.value("launch", "");
        if (!launch.empty() && launch != ticket)
            return;
        auto once = std::exchange(launchConfig, std::nullopt);
        start(j.value("video", false), false, !launch.empty() && once ? &*once : nullptr);
    } else if (action == "save") {
        config = Settings::parse(j.at("settings"));
        save();
        json prefsChanged{{"event", "preferences"}, {"settings", config.serialize()}, {"days", retentionDays()}};
        deliver(web.Get(), prefsChanged);
        if (library.ready)
            deliver(library.web.Get(), prefsChanged);
    } else if (action == "test") {
        config = Settings::parse(j.at("settings"));
        save();
#ifdef CUEFRAME_CHECKS
        if (!fixture)
            throw std::runtime_error("A synthetic source is required in UI tests");
#endif
        audition.start(config, [this](json v) { post(std::move(v)); }, std::move(fixture));
        testing = true;
    } else if (action == "finishTest") {
        audition.finish();
    } else if (action == "adjustTest") {
        audition.adjust(config, [this](json v) { post(std::move(v)); });
    } else if (action == "cancelTest") {
        audition.stop();
        testing = false;
    } else if (action == "micsettings") {
        ShellExecuteW(nullptr, L"open", L"ms-settings:privacy-microphone", nullptr, nullptr, SW_SHOW);
    } else if (action == "refresh") {
        send({{"event", "devices"}, {"devices", devices()}});
    } else if (action == "drag") {
        ReleaseCapture();
        PostMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, GetMessagePos());
    } else if (action == "history") {
        history(j.value("refresh", false) ? "*" : "");
    } else if (action == "historyClean") {
        if (!std::exchange(confirming, false)) {
            send({{"event", "historyCancelled"}});
            return;
        }
        json result;
        try {
            result = cleanUnpinned(j.at("token").get<string>());
        } catch (const std::exception& e) {
            history("*");
            send({{"event", "toast"}, {"text", e.what()}});
            return;
        }
        if (!current.empty() && !isClip(current))
            current.clear();
        history("*");
        auto failed = result.at("failed").size();
        string message = "已清理 " + std::to_string(result.at("deleted").get<size_t>()) + " 项";
        if (failed)
            message += "，" + std::to_string(failed) + " 项未能删除，可重试";
        send({{"event", "toast"}, {"text", message}});
    } else if (action == "historyPin" || action == "historyDelete") {
        // The dialog has already closed when it commits. Its asynchronous
        // close event can be delayed while the WebView is being resized.
        if (action == "historyDelete")
            confirming = false;
        auto name = j.at("name").get<string>();
        auto file = clips() / wide(name);
        auto edit = action == "historyDelete"   ? SavedAction::erase
                    : j.at("value").get<bool>() ? SavedAction::pin
                                                : SavedAction::unpin;
        editSaved(file, j.at("revision").get<string>(), edit);
        if (edit == SavedAction::erase && file == current)
            current.clear();
        history(name);
    } else if (action == "folder") {
        reveal(clips());
    } else if (action == "open") {
        if (isDraft(current))
            return;
        auto p = clips() / wide(j.value("name", ""));
        if (isClip(p))
            display(p);
        else
            throw std::runtime_error("素材已被移走");
    } else if (action == "reveal" || action == "copy" || action == "deliver" || action == "keep" ||
               action == "discard" || action == "pin") {
        if ((!isClip(current) && !isDraft(current)) || utf8(current.filename().native()) != j.value("name", ""))
            throw std::runtime_error("请先打开要使用的素材");
        if (action == "discard") {
            discard(current);
            current.clear();
            send({{"event", "discarded"}});
            return;
        }
        if (action == "pin" || action == "keep") {
            if (isClip(current)) {
                if (action != "pin")
                    throw std::runtime_error("素材已经保存");
                editSaved(current, j.at("revision").get<string>(),
                          j.at("value").get<bool>() ? SavedAction::pin : SavedAction::unpin);
                updateClip();
            } else
                keepCurrent(action == "pin" && j.value("value", true));
            return;
        }
        if ((action == "copy" || action == "deliver") && isDraft(current))
            keepCurrent(false);
        if (action == "reveal" && isClip(current))
            reveal(current);
        if (action == "copy") {
            clipboard.copy(hwnd, current);
            send({{"event", "toast"}, {"text", current.extension() == L".png" ? "已复制 PNG" : "已复制 MP4"}});
        }
        if (action == "deliver") {
            if (ticket.empty() || waitingAck || draftDone)
                throw std::runtime_error("这次请求已处理，请从对话重新打开 CueFrame");
            publishSelection(ticket, current);
            waitingAck = true;
            waitingSince = now();
            readyName = utf8(current.filename().native());
            SetTimer(hwnd, 3, 500, nullptr);
            send({{"event", "waiting"}});
        }
    }
}
void Studio::shutdown() {
    recognition.request_stop();
    desk.queue.clear();
    for (auto& [id, worker] : desk.workers)
        worker.request_stop();
    desk.workers.clear();
    updateWorker.request_stop();
    if (updateProcess)
        CloseHandle(std::exchange(updateProcess, nullptr));
    bubbleTip.reset();
    audition.stop();
    routeKeys(KeyMode::offline);
    if (!ticket.empty() && !draftDone && !waitingAck) {
        try {
            closePanel(ticket);
        } catch (...) {
        }
    }
    disposeTool(canvas);
    disposeTool(library);
    disposeTool(prefs);
    if (composition)
        composition->put_RootVisualTarget(nullptr);
    if (controller)
        controller->Close();
    composition.Reset();
    visual.Reset();
    target.Reset();
    compositor.Reset();
    environment.Reset();
    web.Reset();
    controller.Reset();
}
HRESULT Studio::attach(ICoreWebView2Controller* instance, ToolWindow* tool) {
    auto& controller = tool ? tool->controller : this->controller;
    auto& web = tool ? tool->web : this->web;
    controller = instance;
    check(controller->get_CoreWebView2(&web), "网页控件不可用");
    ComPtr<ICoreWebView2Settings> prefs;
    web->get_Settings(&prefs);
    prefs->put_AreDefaultContextMenusEnabled(FALSE);
    prefs->put_AreDevToolsEnabled(FALSE);
    ComPtr<ICoreWebView2Settings3> settings3;
    if (SUCCEEDED(prefs.As(&settings3)))
        settings3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
    prefs->put_IsStatusBarEnabled(FALSE);
    prefs->put_IsZoomControlEnabled(FALSE);
    ComPtr<ICoreWebView2_3> bridge;
    check(web.As(&bridge), "请更新 Microsoft Edge WebView2 Runtime");
    check(bridge->SetVirtualHostNameToFolderMapping(L"studio.cueframe.invalid", (root() / L"ui").c_str(),
                                                    COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY),
          "找不到界面资源");
    check(bridge->SetVirtualHostNameToFolderMapping(L"clips.cueframe.invalid", clips().c_str(),
                                                    COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS),
          "无法预览本地文件");
    check(bridge->SetVirtualHostNameToFolderMapping(L"drafts.cueframe.invalid", drafts().c_str(),
                                                    COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS),
          "无法预览本机草稿");
    check(bridge->SetVirtualHostNameToFolderMapping(L"board.cueframe.invalid", board::media().c_str(),
                                                    COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW),
          "无法预览画板素材");
    ComPtr<ICoreWebView2Controller2> c2;
    if (SUCCEEDED(controller.As(&c2)))
        c2->put_DefaultBackgroundColor(tool ? COREWEBVIEW2_COLOR{255, BYTE((gate::panel >> 16) & 0xff),
                                                                 BYTE((gate::panel >> 8) & 0xff),
                                                                 BYTE(gate::panel & 0xff)}
                                            : COREWEBVIEW2_COLOR{});
    EventRegistrationToken reg{};
    web->add_NavigationStarting(
        Callback<ICoreWebView2NavigationStartingEventHandler>([](ICoreWebView2*,
                                                                 ICoreWebView2NavigationStartingEventArgs* args) {
            PWSTR url = nullptr;
            args->get_Uri(&url);
            args->put_Cancel(!url || wcscmp(url, appUrl) != 0);
            CoTaskMemFree(url);
            return S_OK;
        }).Get(),
        &reg);
    web->add_NewWindowRequested(
        Callback<ICoreWebView2NewWindowRequestedEventHandler>([](ICoreWebView2*,
                                                                 ICoreWebView2NewWindowRequestedEventArgs* args) {
            args->put_Handled(TRUE);
            return S_OK;
        }).Get(),
        &reg);
    web->add_WebMessageReceived(
        Callback<ICoreWebView2WebMessageReceivedEventHandler>([this,
                                                               tool](ICoreWebView2*,
                                                                     ICoreWebView2WebMessageReceivedEventArgs* args) {
            PWSTR src = nullptr;
            args->get_Source(&src);
            bool ok = src && !wcscmp(src, appUrl);
            CoTaskMemFree(src);
            if (!ok)
                return S_OK;
            PWSTR content = nullptr;
            if (SUCCEEDED(args->get_WebMessageAsJson(&content))) {
                auto j = json::parse(utf8(content), nullptr, false);
                CoTaskMemFree(content);
                if (j.is_object())
                    try {
                        receiveWeb(tool, j, args);
                    } catch (const std::exception& e) {
                        if (tool)
                            deliver(tool->web.Get(), {{"event", "error"}, {"error", e.what()}});
                        else
                            error(e.what());
                    }
            }
            return S_OK;
        }).Get(),
        &reg);
    if (tool)
        fitTool(*tool);
    else
        fitFrame();
    return web->Navigate(appUrl);
}
void Studio::launchWeb() {
    if (!fs::exists(root() / L"ui" / L"Index.html"))
        throw std::runtime_error("缺少界面文件，请解压完整的 CueFrame 插件目录");
    auto hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, (data() / L"WebView").c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([this](HRESULT status,
                                                                                    ICoreWebView2Environment* env) {
            if (FAILED(status) || !env) {
                setupFailure("无法创建 WebView2 环境。请安装或修复 Microsoft Edge WebView2 Runtime。");
                return S_OK;
            }
            environment = env;
            ComPtr<ICoreWebView2Environment3> env3;
            if (FAILED(environment.As(&env3)) ||
                FAILED(env3->CreateCoreWebView2CompositionController(
                    hwnd, Callback<ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler>(
                              [this](HRESULT result, ICoreWebView2CompositionController* control) {
                                  try {
                                      check(result, "无法创建 CueFrame 气泡");
                                      check(attachBubble(control), "无法加载 CueFrame 界面");
                                  } catch (const std::exception& e) {
                                      setupFailure(e.what());
                                  }
                                  return S_OK;
                              })
                              .Get())))
                setupFailure("无法创建气泡，请更新 Microsoft Edge WebView2 Runtime。");
            return S_OK;
        }).Get());
    if (FAILED(hr)) {
        if (MessageBoxW(hwnd, L"CueFrame 需要 Microsoft Edge WebView2 Runtime 显示面板。前往微软官方下载页？",
                        L"缺少 WebView2", MB_YESNO | MB_ICONINFORMATION) == IDYES)
            ShellExecuteW(nullptr, L"open", L"https://developer.microsoft.com/microsoft-edge/webview2/", nullptr,
                          nullptr, SW_SHOW);
        PostMessageW(hwnd, exitNow, 0, 0);
    }
}
LRESULT CALLBACK Studio::dispatch(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto s = static_cast<Studio*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        s->hwnd = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)s);
    }
    auto s = reinterpret_cast<Studio*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!s)
        return DefWindowProcW(h, msg, wp, lp);
    try {
        return s->handle(msg, wp, lp);
    } catch (const std::exception& e) {
        s->error(e.what());
        return 0;
    }
}
LRESULT Studio::handle(UINT msg, WPARAM wp, LPARAM lp) {
    if (bubbleInput(msg, wp, lp))
        return msg == WM_SETCURSOR ? TRUE : 0;
    if (taskbarCreated && msg == taskbarCreated) {
        installTray();
        return 0;
    }
    switch (msg) {
    case WM_CONTEXTMENU:
        bubbleMenu();
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOVE:
        if (controller)
            controller->NotifyParentWindowPositionChanged();
        break;
    case trayMessage:
        trayAction(wp, lp);
        return 0;
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_MINIMIZE || (wp & 0xfff0) == SC_CLOSE) {
            placeBubble();
            return 0;
        }
        break;
    case InstanceGate::inspect:
        if (wp == 2)
            return InstanceGate::toolState | (prefs.visible() ? InstanceGate::settingsVisible : 0) |
                   (library.visible() ? InstanceGate::historyVisible : 0) |
                   (canvas.visible() ? InstanceGate::boardVisible : 0) | InstanceGate::linkState |
                   (owned[recognizeSlot] ? InstanceGate::linkBound : 0) |
                   (recognition.joinable() ? InstanceGate::linkBusy : 0);
        if (wp == 1) {
            if (!observer || !observer->running())
                return InstanceGate::unknown;
            if (observer->selecting())
                return InstanceGate::selecting;
            if (observer->watching())
                return InstanceGate::selectionReady;
            if (observer->saving())
                return InstanceGate::saving;
            return observer->paused() ? InstanceGate::paused : InstanceGate::recording;
        }
        if (overlay) {
            if (overlay->parked())
                return InstanceGate::reviewing;
            if (overlay->selecting())
                return InstanceGate::selecting;
            if (overlay->ready())
                return InstanceGate::selectionReady;
            if (overlay->saving())
                return InstanceGate::saving;
            return overlay->paused() ? InstanceGate::paused : InstanceGate::recording;
        }
        if (!webReady)
            return InstanceGate::launching;
        if (!canSwitch())
            return InstanceGate::protectedView;
        if (desk.active && IsWindowVisible(canvas.hwnd))
            return InstanceGate::boardView;
        return InstanceGate::bubble;
    case WM_COPYDATA: {
        const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if (data && data->dwData == InstanceGate::activateBoard && data->lpData && data->cbData > 0 &&
            data->cbData <= 65534 && data->cbData % sizeof(wchar_t) == 0) {
            if (!canSwitch())
                return FALSE;
            wstring path(static_cast<const wchar_t*>(data->lpData), data->cbData / sizeof(wchar_t));
            if (path.find(L'\0') != wstring::npos)
                return FALSE;
            auto ext = board::extension(path);
            if (path != L"@board" && path != L"@settings" && path != L"@history" && ext != ".frameref" &&
                ext != ".pur")
                return FALSE;
            if (!desk.requested.empty() && desk.requested != path)
                return FALSE;
            desk.requested = path;
            if (webReady)
                openRequested();
            return TRUE;
        }
        if (data && data->dwData == InstanceGate::activateBubble && !data->cbData)
            return activate("", true);
        if (!data || data->dwData != InstanceGate::activate)
            return FALSE;
        if (!data->cbData)
            return activate("");
        if (data->cbData != 32 || !data->lpData)
            return FALSE;
        return activate(string(static_cast<const char*>(data->lpData), 32));
    }
    case InstanceGate::refresh:
        if (closing)
            return 0;
        switch (wp) {
        case InstanceGate::checkHistory:
            return !waitingAck && !confirming ? 1 : 0;
        case InstanceGate::keysChanged:
            refreshKeys();
            return keyMode == KeyMode::normal ? 1 : 2;
        case InstanceGate::preferencesChanged:
            config = Settings::parse(readJson(data() / L"settings.json"));
            send({{"event", "preferences"}, {"settings", config.serialize()}, {"days", retentionDays()}});
            return overlay || testing ? 2 : 1;
        case InstanceGate::historyChanged:
            if (!current.empty() && !isDraft(current) && !waitingAck) {
                if (isClip(current))
                    updateClip();
                else {
                    send({{"event", "removed"}, {"name", utf8(current.filename().native())}});
                    current.clear();
                }
            }
            send({{"event", "historyChanged"}});
            return 1;
        }
        return 0;
    case InstanceGate::retire:
        if (Recorder::finishingInBackground())
            return 2;
        if (wp && (!updateProcess || GetProcessId(updateProcess) != wp || !safeToRestart()))
            return 0;
        if (closing)
            return 1;
        if (desk.dirty && canSwitch() && !observer) {
            // A board may be edited for days. Do not strand a second process
            // holding the instance lock until a future manual save.
            showBoard();
            sendBoard({{"event", "board"}, {"what", "notice"}, {"text", "请先保存画板，再打开新版 CueFrame"}});
            return 0;
        }
        if (observer || !canSwitch() || recognition.joinable() || protectTool() || desk.busy() || desk.dirty)
            return 2;
        closing = true;
        PostMessageW(hwnd, exitNow, 0, 0);
        return 1;
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK || wp == WTS_CONSOLE_DISCONNECT || wp == WTS_REMOTE_DISCONNECT) {
            recognition.request_stop();
            bubbleTip.hide();
            audition.finish();
            if (overlay)
                overlay->pauseForLock();
            if (observer)
                observer->pauseForLock();
        }
        return 0;
    case WM_DPICHANGED: {
        RECT r = *reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd, nullptr, r.left, r.top, width(r), height(r), SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_NCCALCSIZE:
        return 0;
    case WM_NCACTIVATE:
        return TRUE;
    case WM_NCPAINT:
        return 0;
    case WM_NCHITTEST:
        return HTCLIENT;
    case refreshMessage:
        refreshKeys();
        return 0;
    case WM_HOTKEY:
        if (wp >= hotStart && wp < hotStart + owned.size() && owned[wp - hotStart]) {
            const auto key = bindings[wp - hotStart];
            if (key.vk == HIWORD(lp) && key.flags == LOWORD(lp)) {
                if (wp == hotStart + recognizeSlot)
                    recognizeClipboard();
                else if (canSwitch())
                    send({{"event", "shortcut"}, {"video", wp == hotStart + 1}});
            }
        }
        return 0;
    case WM_ENTERSIZEMOVE:
        bubbleTip.hide();
        break;
    case WM_EXITSIZEMOVE:
        rememberBubble();
        break;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        if (!overlay && !closing && !IsIconic(hwnd))
            placeBubble();
        break;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED)
            PostMessageW(hwnd, restoreBubble, 0, 0);
        else
            fitFrame();
        return 0;
    case restoreBubble:
        if (IsIconic(hwnd))
            placeBubble();
        return 0;
    case WM_TIMER:
        if (wp == updateTimer) {
            pollUpdates();
            SetTimer(hwnd, updateTimer, update.development ? 15000 : 15 * 60 * 1000, nullptr);
        }
        if (wp == updateHintTimer) {
            KillTimer(hwnd, updateHintTimer);
            bubbleTip.hide();
        }
        if (wp == trayTimer)
            installTray();
        if (wp == 3)
            syncTicket();
        if (wp == 4 && !overlay && !waitingAck)
            cleanExpired();
        if (wp == 5) {
            checkUpdateProcess();
            ensureFloating();
        }
        if (wp == 5 && !closing && !overlay && InstanceGate::dismissLegacy()) {
            activate("");
            if (IsIconic(hwnd))
                ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
        }
        return 0;
    case packet: {
        std::deque<json> pending;
        {
            std::lock_guard guard(inboxLock);
            pending.swap(inbox);
        }
        for (auto& m : pending) {
            if (m.value("event", "") == "recognized") {
                finishRecognition(m);
                continue;
            }
            if (m.value("event", "") == "recognizeProgress") {
                if (recognition.joinable() && !recognition.get_stop_token().stop_requested())
                    recognizeHint(m.at("text").get<string>());
                continue;
            }
            if (m.value("event", "") == "boardDialog") {
                if (!closing)
                    boardWebMessage(m.at("request"), nullptr);
                continue;
            }
            if (m.value("event", "") == "boardTask") {
                if (!closing)
                    boardResult(std::move(m));
                continue;
            }
            if (m.value("event", "") == "updateTask") {
                if (!closing)
                    receiveUpdate(m);
                continue;
            }
            if (m.value("event", "") == "audition" || m.value("event", "") == "error")
                testing = false;
            if (m.value("event", "") == "error" && prefs.ready)
                deliver(prefs.web.Get(), m);
            else
                send(m);
        }
        return 0;
    }
    case completed:
        endCapture();
        return 0;
    case observerDone:
        endObserver();
        return 0;
    case WM_CLOSE:
        placeBubble();
        return 0;
    case exitNow:
        if (overlay) {
            overlay->requestClose();
            return 0;
        }
        closing = true;
        shutdown();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        removeTray();
        WTSUnRegisterSessionNotification(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
bool Studio::canSwitch() const {
    return !closing && !overlay && !(observer && observer->selecting()) && !library.fullscreen && !waitingAck &&
           !testing && !confirming && !isDraft(current) && keyMode != KeyMode::editing;
}
bool Studio::activate(const string& id, bool asBubble) {
    if (closing)
        return false;
    if (hwnd && overlay) {
        // An empty ticket is a user re-opening the app. A panel must never
        // adopt another selection or redirect the running capture.
        if (!id.empty() && id != ticket)
            return false;
        if (!overlay->running())
            return false;
        if (overlay->selecting()) {
            overlay->requestClose();
        } else if (overlay->ready()) {
            bool prompt = !overlay->parked();
            overlay->park();
            placeBubble();
            if (prompt)
                selectionOpenedLibrary = !library.wanted;
            openLibrary(true);
            if (prompt && library.ready)
                send({{"event", "selectionPending"}});
        } else
            overlay->revealTools();
        return true;
    }
    if (hwnd)
        placeBubble();
    if (id.empty() || id == ticket)
        return true;
    if (!canSwitch() || !validToken(id))
        return false;
    auto request = readJson(receipt(id));
    if (request.value("state", "") != "pending")
        return false;
    // A panel can replace an idle request. Its new identity must never
    // inherit another conversation's media or unacknowledged delivery.
    auto next = request.value("mode", "home");
    // Panel overrides belong to the one explicitly requested shot or video.
    // Never replace the preferences displayed by an already-open settings tool.
    std::optional<Settings> once;
    if ((next == "shot" || next == "video") && request.contains("settings"))
        once = Settings::parse(request.at("settings"));
    if (!ticket.empty() && !draftDone)
        closePanel(ticket);
    current.clear();
    readyName.clear();
    recognition.request_stop();
    ticket = id;
    draftDone = false;
    mode = next;
    launchConfig = std::move(once);
    if (hwnd) {
        SetWindowTextW(hwnd, (L"CueFrame   /   " + wide(ticket.substr(0, 4))).c_str());
        SetTimer(hwnd, 3, 1400, nullptr);
        if (webReady)
            receive({{"action", "ready"}});
    }
    return true;
}
int Studio::run(string id, bool asBubble, bool updating, const fs::path& board) {
    InstanceGate gate;
    if (!gate.enter(id, InstanceGate::version(), asBubble, updating, board))
        return 0;
    desk.requested = board;
    loadBubble();
    config = Settings::parse(readJson(data() / L"settings.json"));
    if (!id.empty() && !activate(id))
        return 0;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = dispatch;
    wc.lpszClassName = InstanceGate::windowClass();
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
    wc.hIconSm =
        static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                      GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground =
        CreateSolidBrush(RGB((gate::panel >> 16) & 0xff, (gate::panel >> 8) & 0xff, gate::panel & 0xff));
    RegisterClassExW(&wc);
    POINT cursor{};
    GetCursorPos(&cursor);
    auto wa = workArea(rect(cursor.x, cursor.y, 1, 1));
    auto dpi = GetDpiForSystem();
    launchArea = wa;
    int w = MulDiv(gate::bubbleWidth, dpi, 96), h = MulDiv(gate::bubbleHeight, dpi, 96);
    wstring caption = L"CueFrame";
    if (!ticket.empty())
        caption += L"   /   " + wide(ticket.substr(0, 4));
    hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, caption.c_str(), WS_POPUP,
                           wa.left + (width(wa) - w) / 2, wa.top + (height(wa) - h) / 2, w, h, nullptr, nullptr,
                           wc.hInstance, this);
    if (!hwnd)
        throw std::runtime_error("无法创建窗口");
    gate.ready(hwnd);
    installTray();
    WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION);
    cleanExpired();
    SetTimer(hwnd, 4, 15 * 60 * 1000, nullptr);
    SetTimer(hwnd, 5, 1800, nullptr);
    if (!ticket.empty())
        SetTimer(hwnd, 3, 1400, nullptr);
    launchWeb();
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return int(msg.wParam);
}
} // namespace cf

namespace cf {
bool Studio::canQuitFromTray() const {
    return !closing && !overlay && !observer && !waitingAck && !confirming && !protectTool();
}

void Studio::quitFromTray() {
    if (!canQuitFromTray())
        return;
    if (isDraft(current)) {
        openLibrary(true);
        quitPending = true;
        send({{"event", "closing"}});
        return;
    }
    if (desk.busy() || desk.dirty) {
        showBoard({{"quit", true}});
        return;
    }
    closing = true;
    PostMessageW(hwnd, exitNow, 0, 0);
}
void Studio::releaseKeys() {
    for (int i : idleSlots) {
        if (owned[i])
            UnregisterHotKey(hwnd, hotStart + i);
        owned[i] = false;
    }
}
void Studio::routeKeys(KeyMode mode) {
    // A recorder, a key editor and a launcher must never all interpret the
    // same key. Publish only the role and busy state, never a panel ticket.
    if (keyMode == KeyMode::offline && mode != KeyMode::offline)
        launcher = ticket.empty();
    keyMode = mode;
    releaseKeys();
    if (mode == KeyMode::offline)
        RemovePropW(hwnd, keyMarker);
    else {
        ULONG_PTR flags = launcher ? localWindow : linkedWindow;
        if (mode == KeyMode::editing || mode == KeyMode::capturing)
            flags |= suspended;
        if (mode == KeyMode::capturing)
            flags |= capturing;
        SetPropW(hwnd, keyMarker, reinterpret_cast<HANDLE>(flags));
    }
    // Release the previous owner's Win32 registration before moving it.
    for (auto peer : keyPeers(hwnd).windows)
        if (!SendMessageTimeoutW(peer, refreshMessage, 0, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 120, nullptr))
            PostMessageW(peer, refreshMessage, 0, 0);
    refreshKeys();
}
void Studio::refreshKeys() {
    releaseKeys();
    if (keyMode == KeyMode::offline)
        return;
    bindings = getBindings();
    if (keyMode != KeyMode::normal)
        return;
    auto peers = keyPeers(hwnd);
    // With two linked windows there is no unambiguous conversation target.
    // A standalone launcher is always a local, unlinked destination.
    bool here = launcher || peers.windows.empty();
    vector<int> conflicts;
    if (here && !(peers.flags & suspended)) {
        for (int i : idleSlots) {
            owned[i] = bindings[i].bind(hwnd, hotStart + i);
            if (!owned[i] && bindings[i].vk)
                conflicts.push_back(i);
        }
    }
    if (webReady)
        send({{"event", "bindings"},
              {"keys", shortcuts(bindings)},
              {"conflicts", conflicts},
              {"scope", here                          ? "here"
                        : (peers.flags & localWindow) ? "launcher"
                                                      : "ambiguous"}});
}
void Studio::keepCurrent(bool pin) {
    current = keep(current, pin);
    updateClip();
}
void Studio::updateClip() {
    json j = clipInfo(current);
    j["event"] = "retained";
    send(j);
}
void Studio::syncTicket() {
    if (ticket.empty() || draftDone) {
        KillTimer(hwnd, 3);
        return;
    }
    auto j = readJson(receipt(ticket));
    if (!webReady || j.empty())
        return;
    string state = j.value("state", "");
    if (waitingAck && state == "delivered" && j.value("name", "") == readyName) {
        waitingAck = false;
        draftDone = true;
        KillTimer(hwnd, 3);
        send({{"event", "ack"}, {"name", readyName}});
        return;
    }
    if (state == "closed" || (waitingAck && now() - waitingSince > 25 * second)) {
        bool timedOut = waitingAck;
        waitingAck = false;
        KillTimer(hwnd, 3);
        if (state != "closed")
            closePanel(ticket);
        ticket.clear();
        launchConfig.reset();
        SetWindowTextW(hwnd, L"CueFrame");
        send({{"event", "detached"}, {"timeout", timedOut}});
    }
}
} // namespace cf

#include "studio.h"
#include "board_store.h"
#include "board_links.h"
#include "controls.h"
#include "storage.h"
#include "instance.h"
#include "board_association.h"
#include <wincrypt.h>
#include <shobjidl.h>

namespace cf {
using Microsoft::WRL::Callback;
namespace {
string assetText(int id) {
    auto mod = GetModuleHandleW(nullptr);
    auto res = FindResourceW(mod, MAKEINTRESOURCEW(id), RT_RCDATA);
    auto ptr = res ? LockResource(LoadResource(mod, res)) : nullptr;
    if (!ptr || !SizeofResource(mod, res))
        throw std::runtime_error("参考画板资源缺失");
    return {static_cast<const char*>(ptr), SizeofResource(mod, res)};
}
wstring boardScript() {
    string text = "(()=>{ 'use strict'; try { const boardCSS=" + json(assetText(210)).dump() + ";\n";
    for (int i = 211; i <= 218; ++i)
        text += assetText(i) + "\n";
    text += "return true;}catch(e){return String(e?.stack||e)}})()";
    return wide(text);
}
fs::path itemPath(IShellItem* item) {
    PWSTR path{};
    check(item->GetDisplayName(SIGDN_FILESYSPATH, &path), "请选择本地文件");
    fs::path file(path);
    CoTaskMemFree(path);
    return file;
}
vector<fs::path> chooseFiles(HWND hwnd, const string& mode, const string& suffix = ".png") {
    static constexpr COMDLG_FILTERSPEC import[] = {
        {L"图片、GIF 与视频", L"*.png;*.jpg;*.jpeg;*.webp;*.gif;*.bmp;*.avif;*.tif;*.tiff;*.mp4;*.m4v;*.mov;*.webm;*."
                              L"mkv;*.avi;*.wmv;*.mpg;*.mpeg;*.flv;*.m2ts"},
        {L"所有文件", L"*.*"}};
    static constexpr COMDLG_FILTERSPEC boards[] = {
        {L"画板", L"*.frameref;*.pur"}, {L"FrameRef 画板", L"*.frameref"}, {L"PureRef 画板", L"*.pur"}};
    bool multi = mode == "import";
    if (multi || mode == "relink" || mode == "open") {
        ComPtr<IFileOpenDialog> picker;
        check(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&picker)),
              "无法打开文件选择器");
        FILEOPENDIALOGOPTIONS flags{};
        picker->GetOptions(&flags);
        picker->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_NOCHANGEDIR |
                           (multi ? FOS_ALLOWMULTISELECT : 0));
        if (mode == "open")
            picker->SetFileTypes(UINT(std::size(boards)), boards);
        else
            picker->SetFileTypes(UINT(std::size(import)), import);
        picker->SetTitle(mode == "open" ? L"打开画板" : multi ? L"导入素材" : L"重新定位素材");
        if (picker->Show(hwnd) != S_OK)
            return {};
        ComPtr<IShellItemArray> items;
        check(picker->GetResults(&items), "未能获取文件");
        DWORD count{};
        items->GetCount(&count);
        if (count > board::maxItems)
            throw std::runtime_error("一次最多导入 4096 项");
        vector<fs::path> files;
        for (DWORD i = 0; i < count; ++i) {
            ComPtr<IShellItem> item;
            check(items->GetItemAt(i, &item), "未能读取文件");
            files.push_back(itemPath(item.Get()));
        }
        return files;
    }
    const bool save = mode == "save";
    wstring ext = save ? L"frameref" : suffix == ".gif" ? L"gif" : suffix == ".mp4" ? L"mp4" : L"png";
    const wstring mask = L"*." + ext;
    COMDLG_FILTERSPEC filter{save ? L"FrameRef 画板" : L"导出素材", mask.c_str()};
    ComPtr<IFileSaveDialog> picker;
    check(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&picker)),
          "无法打开保存对话框");
    FILEOPENDIALOGOPTIONS options{};
    picker->GetOptions(&options);
    picker->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_NOCHANGEDIR | FOS_STRICTFILETYPES);
    picker->SetTitle(save ? L"保存画板" : L"导出");
    picker->SetFileTypes(1, &filter);
    picker->SetDefaultExtension(ext.c_str());
    picker->SetFileName(save ? L"参考画板" : L"CueFrame");
    if (picker->Show(hwnd) != S_OK)
        return {};
    ComPtr<IShellItem> item;
    check(picker->GetResult(&item), "无法读取保存位置");
    return {itemPath(item.Get())};
}
vector<fs::path> fileDrop(ICoreWebView2WebMessageReceivedEventArgs* args) {
    ComPtr<ICoreWebView2WebMessageReceivedEventArgs2> args2;
    ComPtr<ICoreWebView2ObjectCollectionView> objects;
    vector<fs::path> files;
    if (FAILED(args->QueryInterface(IID_PPV_ARGS(&args2))) || FAILED(args2->get_AdditionalObjects(&objects)) ||
        !objects)
        return files;
    UINT count{};
    objects->get_Count(&count);
    if (count > board::maxItems)
        throw std::runtime_error("一次最多拖入 4096 项");
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IUnknown> object;
        ComPtr<ICoreWebView2File> file;
        PWSTR path{};
        if (SUCCEEDED(objects->GetValueAtIndex(i, &object)) && object && SUCCEEDED(object.As(&file)) &&
            SUCCEEDED(file->get_Path(&path)) && path && *path)
            files.emplace_back(path);
        CoTaskMemFree(path);
    }
    return files;
}
vector<fs::path> pastedFiles(HWND hwnd) {
    vector<fs::path> out;
    if (!OpenClipboard(hwnd))
        return out;
    struct Close {
        ~Close() { CloseClipboard(); }
    } close;
    auto drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
    if (!drop)
        return out;
    auto n = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
    if (n > board::maxItems)
        throw std::runtime_error("一次最多粘贴 4096 项");
    for (UINT i = 0; i < n; ++i) {
        wstring file(DragQueryFileW(drop, i, nullptr, 0) + 1, 0);
        file.resize(DragQueryFileW(drop, i, file.data(), UINT(file.size())));
        if (!file.empty())
            out.emplace_back(file);
    }
    return out;
}
string fromBase64(const string& data) {
    DWORD len{};
    if (data.empty() || data.size() > 48 * 1024 * 1024 ||
        !CryptStringToBinaryA(data.data(), DWORD(data.size()), CRYPT_STRING_BASE64, nullptr, &len, nullptr, nullptr))
        throw std::runtime_error("请通过「导入」添加大文件");
    string decoded(len, 0);
    if (!CryptStringToBinaryA(data.data(), DWORD(data.size()), CRYPT_STRING_BASE64,
                              reinterpret_cast<BYTE*>(decoded.data()), &len, nullptr, nullptr))
        throw std::runtime_error("无法读取图片");
    return decoded;
}
json reply(int id, const json& value = json::object()) {
    return {{"event", "board"}, {"what", "result"}, {"id", id}, {"value", value}};
}
string prettyError(const std::exception& ex) {
    if (dynamic_cast<const fs::filesystem_error*>(&ex))
        return "无法访问画板文件，请检查文件、磁盘空间和权限";
    if (dynamic_cast<const json::exception*>(&ex))
        return "画板数据无法识别";
    return ex.what();
}
} // namespace

void Studio::boardTop() {
    if (desk.active && !compact && !overlay)
        SetWindowPos(hwnd, desk.top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}
void Studio::showBoard(json intent) {
    if (!webReady || closing || overlay || testing || waitingAck || isDraft(current))
        return;
    if (compact)
        collapse(false);
    if (!desk.requested.empty()) {
        if (desk.requested == L"@board")
            desk.requested.clear();
        else
            intent["open"] = true;
    }
    if (!desk.mounted) {
        desk.intent = std::move(intent);
        if (desk.loading)
            return;
        auto js = boardScript();
        desk.loading = true;
        auto hr = web->ExecuteScript(
            js.c_str(), Callback<ICoreWebView2ExecuteScriptCompletedHandler>([this](HRESULT hr, LPCWSTR response) {
                            desk.loading = false;
                            if (closing)
                                return S_OK;
                            if (FAILED(hr) || !response || wcscmp(response, L"true")) {
                                error("画板加载失败，请重新打开 CueFrame");
                                return S_OK;
                            }
                            desk.mounted = true;
                            showBoard(std::exchange(desk.intent, json::object()));
                            return S_OK;
                        }).Get());
        if (FAILED(hr)) {
            desk.loading = false;
            throw std::runtime_error("无法初始化画板");
        }
        return;
    }
    if (!desk.active) {
        desk.active = true;
        GetWindowRect(hwnd, &desk.previous);
        auto area = workArea(desk.previous);
        auto dest = desk.bounds;
        if (IsRectEmpty(&dest) || !MonitorFromRect(&dest, MONITOR_DEFAULTTONULL)) {
            const auto dpi = GetDpiForWindow(hwnd);
            int w = min(int(width(area) * .91), MulDiv(1440, dpi, 96));
            int h = min(int(height(area) * .9), MulDiv(940, dpi, 96));
            dest = rect(area.left + (width(area) - w) / 2, area.top + (height(area) - h) / 2, w, h);
        }
#ifdef CUEFRAME_CHECKS
        dest = rect(desktop().left - 2600, desktop().top - 1600, 1280, 800);
#endif
        SetWindowPos(hwnd, desk.top ? HWND_TOPMOST : HWND_NOTOPMOST, dest.left, dest.top, width(dest), height(dest),
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        fitFrame();
    }
    send({{"event", "board"}, {"what", "show"}, {"intent", std::move(intent)}});
}
void Studio::hideBoard() {
    if (!desk.active)
        return;
    if (compact)
        collapse(false);
    if (fullscreen)
        fitVideo(false);
    desk.active = false;
    GetWindowRect(hwnd, &desk.bounds);
    send({{"event", "board"}, {"what", "hide"}});
    auto r = desk.previous;
    auto area = workArea(r);
    if (!MonitorFromRect(&r, MONITOR_DEFAULTTONULL) && !(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE)) {
        int w = min(width(r), width(area)), h = min(height(r), height(area));
        r = rect(area.left + (width(area) - w) / 2, area.top + (height(area) - h) / 2, w, h);
    }
    SetWindowPos(hwnd, HWND_NOTOPMOST, r.left, r.top, width(r), height(r), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    fitFrame();
}
void Studio::returnToBoard() {
    routeKeys(KeyMode::normal);
    reopening = requestBubble = false;
    if (controller)
        controller->put_IsVisible(TRUE);
    bool passive = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE) != 0;
    ShowWindow(hwnd, passive ? SW_SHOWNOACTIVATE : SW_SHOW);
    boardTop();
    if (!passive)
        SetForegroundWindow(hwnd);
    string warning = result ? result->error : "";
    int importId = 0;
    if (result && !result->path.empty()) {
        auto delivery = saveAndCopy(result->path, true);
        if (!delivery.error.empty())
            warning = delivery.error;
        if (!delivery.saved) {
            send({{"event", "board"}, {"what", "captured"}});
            hideBoard();
            result->detail["warning"] = warning;
            display(result->path, result->detail);
            result.reset();
            return;
        }
        try {
            queueBoard({{{"op", "import"}, {"id", --desk.captureId}}, {delivery.path}});
            importId = desk.captureId;
        } catch (...) {
            warning = "素材已保存到历史，未能自动加入画板";
        }
    }
    result.reset();
    send({{"event", "board"}, {"what", "captured"}, {"importId", importId}, {"warning", warning}});
}
void Studio::queueBoard(board::Request request) {
    if (desk.queue.size() >= board::maxItems)
        throw std::runtime_error("排队任务过多，请稍后再试");
    desk.queue.push_back(std::move(request));
    pumpBoard();
}
void Studio::pumpBoard() {
    // Two slow web requests must not block a screenshot, local import or save.
    // Limit network access and media decoding independently.
    while (!desk.queue.empty() && !closing) {
        const auto online = [](const auto& job) {
            const auto& op = job.args.at("op");
            return op == "probe" || op == "download" || op == "prepare";
        };
        auto next = std::find_if(desk.queue.begin(), desk.queue.end(), [&](const auto& job) {
            return online(job) ? desk.networkJobs < 2 : desk.workers.size() - desk.networkJobs < 2;
        });
        if (next == desk.queue.end())
            break;
        auto job = std::move(*next);
        desk.queue.erase(next);
        const int id = job.args.at("id").get<int>();
        if (desk.workers.contains(id))
            continue;
        const bool network = online(job);
        desk.workers.try_emplace(id, [this, id, network, task = std::move(job)](std::stop_token stop) {
            json packet = reply(id);
            packet["network"] = network;
            packet["event"] = "boardTask";
            packet["op"] = task.args.at("op");
            try {
                auto progress = [this, id](const json& p) {
                    post({{"event", "board"}, {"what", "progress"}, {"id", id}, {"value", p}});
                };
                packet["value"] = board::execute(task, stop, progress);
            } catch (const std::exception& ex) {
                packet["error"] = prettyError(ex);
            }
            post(std::move(packet));
        });
        if (network)
            ++desk.networkJobs;
    }
}
void Studio::boardResult(json j) {
    if (j.value("network", false))
        --desk.networkJobs;
    j.erase("network");
    desk.workers.erase(j.at("id").get<int>());
    pumpBoard();
    j["event"] = "board";
    auto& value = j["value"];
    try {
        if (!j.contains("error") && value.contains("file")) {
            desk.file = wide(value.at("file").get<string>());
            value.erase("file");
            value["title"] = utf8(desk.file.stem().native());
            value["saved"] = !desk.file.empty();
            desk.dirty = value.value("dirty", false);
        }
        if (j.at("op") == "copy" && !j.contains("error")) {
            vector<fs::path> list;
            for (auto& name : value.at("copies"))
                list.push_back(board::exports() / wide(name.get<string>()));
            fs::path image;
            if (value.contains("image"))
                image = board::exports() / wide(value.at("image").get<string>());
            clipboard.publishFiles(hwnd, list, image);
            value = {{"count", list.size()}};
        }
    } catch (const std::exception& ex) {
        j["error"] = prettyError(ex);
    }
    send(j);
}
void Studio::boardWebMessage(const json& j, ICoreWebView2WebMessageReceivedEventArgs* args) {
    if (closing)
        return;
    try {
        auto op = j.value("op", "");
        // File dialogs run a modal message loop. Return to the window queue
        // before opening one, rather than blocking a WebView2 callback.
        if (args && (op == "open" || op == "import" || op == "relink" || op == "save" || op == "export"))
            post({{"event", "boardDialog"}, {"request", j}});
        else if (op == "drop" && desk.active)
            receiveBoard(j, fileDrop(args));
        else
            receiveBoard(j);
    } catch (const std::exception& ex) {
        auto result = reply(j.value("id", 0));
        result["error"] = prettyError(ex);
        send(result);
    }
}

void Studio::receiveBoard(const json& j, vector<fs::path> files) {
    const auto op = j.value("op", "");
    const int id = j.value("id", 0);
    if (op == "show") {
        if (!canSwitch()) {
            error("请先完成当前操作");
            return;
        }
        showBoard({{"history", j.value("name", "")}});
        return;
    }
    if (!desk.mounted)
        return;
    if (op == "draft") {
        desk.dirty = j.value("dirty", true);
        if (j.value("reset", false))
            desk.file.clear();
        board::remember(j.at("doc"), desk.file, desk.dirty);
        if (id)
            send(reply(id));
        return;
    }
    if (op == "cancel") {
        int key = j.at("task").get<int>();
        if (desk.workers.contains(key))
            desk.workers.at(key).request_stop();
        else if (std::erase_if(desk.queue, [&](const auto& job) { return job.args.at("id") == key; })) {
            auto cancelled = reply(key);
            cancelled["error"] = "已取消";
            send(cancelled);
        }
        return;
    }
    if (op == "dirty") {
        desk.dirty = true;
        return;
    }
    if (op == "release") {
        desk.requested.clear();
        return;
    }
    if (op == "top") {
        desk.top = j.value("value", false);
        boardTop();
        return;
    }
    if (!desk.active || overlay || compact) {
        if (id) {
            auto cancelled = reply(id);
            cancelled["error"] = "已取消";
            send(cancelled);
        }
        return;
    }
    if (op == "hide") {
        hideBoard();
        return;
    }
    if (op == "screen") {
        fitVideo(j.value("value", false));
        send({{"event", "board"}, {"what", "screen"}, {"value", fullscreen}});
        return;
    }
    if (op == "capture") {
        if (!desk.capture && !testing && !confirming) {
            if (fullscreen)
                fitVideo(false);
            start(j.value("video", false));
        }
        return;
    }
    if (op == "exit") {
        if (!desk.busy() && canQuitFromTray() && !isDraft(current)) {
            board::remember(j.at("doc"), desk.file, desk.dirty);
            closing = true;
            PostMessageW(hwnd, exitNow, 0, 0);
        } else
            send({{"event", "board"}, {"what", "notice"}, {"text", "请先完成或取消正在进行的任务"}});
        return;
    }
    if (op == "external") {
        auto url = j.at("url").get<string>();
        if (!board::publicLink(url))
            throw std::runtime_error("仅支持公开的 HTTP 或 HTTPS 链接");
        ShellExecuteW(hwnd, L"open", wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (op == "history") {
        send(reply(id, desktopHistory()));
        return;
    }
    if (op == "associate") {
#ifndef CUEFRAME_CHECKS
        board::offerAssociation();
#endif
        send(reply(id));
        return;
    }
    if (op == "capabilities") {
        send(reply(id, board::capabilities()));
        return;
    }
    if (op == "image") {
        auto ext = j.value("ext", ".png");
        if (board::mediaType(ext) != "image" && ext != ".gif")
            throw std::runtime_error("不支持粘贴的图片格式");
        auto key = board::ingestData(fromBase64(j.at("data").get_ref<const string&>()), ext);
        send(reply(id, {{"assets", json::array({board::asset(key, "粘贴" + ext)})}}));
        return;
    }
    if (op == "reset") {
        desk.file.clear();
        desk.dirty = false;
        board::remember(board::blank(), {}, false);
        send(reply(id));
        return;
    }
    if (id <= 0)
        return;
    board::Request request{j};
    auto cancelled = [&] { send(reply(id, {{"cancelled", true}})); };
    if (op == "open" || op == "import" || op == "relink") {
        if (op == "open" && j.value("pending", false) && !desk.requested.empty())
            request.files = {std::exchange(desk.requested, fs::path{})};
        else
            request.files = chooseFiles(hwnd, op);
        if (request.files.empty())
            return cancelled();
    } else if (op == "drop" || op == "paste") {
        if (op == "paste")
            files = pastedFiles(hwnd);
        if (files.empty())
            return cancelled();
        if (files.size() == 1 &&
            (board::extension(files[0]) == ".frameref" || board::extension(files[0]) == ".pur")) {
            desk.requested = files.front();
            send(reply(id, {{"open", true}}));
            return;
        }
        request.files = std::move(files);
        request.args["op"] = "import";
    } else if (op == "saved") {
        const auto& names = j.at("names");
        if (!names.is_array() || names.size() > board::maxItems)
            throw std::runtime_error("所选素材数量无效");
        for (auto& name : names) {
            auto file = clips() / wide(name.get<string>());
            if (!isClip(file))
                throw std::runtime_error("历史素材已移走");
            request.files.push_back(file);
        }
        request.args["op"] = "import";
    } else if (op == "save" || op == "export") {
        if (op == "save" && !desk.file.empty() && !j.value("as", false))
            request.dest = desk.file;
        else {
            auto choice = chooseFiles(hwnd, op, j.value("suffix", ".png"));
            if (choice.empty())
                return cancelled();
            request.dest = choice.front();
        }
    }
    queueBoard(std::move(request));
}
} // namespace cf

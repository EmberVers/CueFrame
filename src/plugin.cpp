#include "plugin.h"
#include "controls.h"
#include "instance.h"
#include "keys.h"
#include "version.h"
namespace cf {
static constexpr const char* uiUri = "ui://cueframe/input-" CUEFRAME_VERSION ".html";
static constexpr const char* mime = "text/html;profile=mcp-app";
static string packageHtml() {
    const auto ui = root() / L"ui";
    auto html = readFile(ui / L"Index.html");
    auto replace = [&](std::string_view text, const string& repl) {
        auto target = html.find(text);
        if (target == string::npos)
            throw std::runtime_error("界面资源不完整，请重新安装 CueFrame");
        html.replace(target, text.size(), repl);
    };
    // An MCP panel is a single offline resource, without access to the
    // desktop's virtual host or optional local web fonts.
    replace("connect-src https://board.cueframe.invalid;", "connect-src 'none';");
    for (int i = 0; i < 2; ++i)
        replace(" https://board.cueframe.invalid;", ";");
    for (auto name : {"gate.css", "style.css"})
        replace(string("<link rel=\"stylesheet\" href=\"") + name + "\">",
                "<style>" + readFile(ui / name) + "</style>");
    for (auto name : {"gate.js", "view.js", "app.js"})
        replace(string("<script src=\"") + name + "\"></script>", "<script>" + readFile(ui / name) + "</script>");
    replace(std::string_view("@CUEFRAME_VERSION@"), CUEFRAME_VERSION);
    return html;
}
fs::path receipt(const string& id) {
    if (!validToken(id))
        throw std::runtime_error("面板请求无效");
    return data() / L"Handoff" / (wide(id) + L".json");
}
void closePanel(const string& id) {
    auto p = receipt(id);
    if (fs::exists(p) && readJson(p).value("state", "") != "delivered")
        writeFile(p, json{{"state", "closed"}}.dump());
}
void publishSelection(const string& id, const fs::path& file) {
    if (!isClip(file))
        throw std::runtime_error("素材不存在，请检查保存目录");
    if (readJson(receipt(id)).value("state", "") != "pending")
        throw std::runtime_error("面板已关闭，可直接复制素材");
    writeFile(receipt(id),
              json{{"state", "selected"}, {"name", utf8(file.filename().native())}, {"expires", unixSeconds() + 25}}
                  .dump());
}
static PROCESS_INFORMATION launchStudio(const wstring& flags, const fs::path& binary = executable()) {
    auto cmd = L"\"" + binary.wstring() + L"\"" + flags;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(binary.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr,
                        binary.parent_path().parent_path().c_str(), &si, &pi))
        throw std::runtime_error("无法启动本机 CueFrame 窗口");
    CloseHandle(pi.hThread);
    return pi;
}
// Creating a process does not prove a launcher is visible. The child may
// exit immediately after handing off to a hidden instance.
json openLauncher(const string& view, const fs::path& installed) {
    const bool bubble = view == "window" || view == "bubble"; // legacy clients still send window
    if (!bubble && view != "board" && view != "settings" && view != "history")
        throw std::runtime_error("请选择气泡、设置、本地素材或参考画板");
    auto state = InstanceGate::windowStatus();
    if (state.value("state", "") == "capture" && !state.value("visible", false)) {
        const bool raised = InstanceGate::recoverLegacyTools();
        return {{"state", "capture"}, {"window", state}, {"toolbarRaised", raised}};
    }
    // A tool request must not start an upgrade or interrupt a live selection.
    auto blocked = [](const string& mode) {
        return mode == "selecting" || mode == "ready" || mode == "reviewing" || mode == "recording" ||
               mode == "paused" || mode == "saving" || mode == "capture" || mode == "protected";
    };
    if (!bubble && blocked(state.value("state", "")))
        return {{"state", "protected"}, {"window", state}};
    auto pi = launchStudio(bubble ? L" --bubble" : L" --" + wide(view),
                           installed.empty() ? executable() : installed);
    struct Release {
        HANDLE process;
        ~Release() { CloseHandle(process); }
    } hold{pi.hProcess};
    // The WebView profile may still be shutting down after a rapid restart.
    // A cold bubble needs the same startup allowance as a tool window.
    const bool warmBubble = bubble && installed.empty() && state.contains("tools") && state.at("state") != "launching";
    const auto until = GetTickCount64() + (warmBubble ? 5000 : 15000);
    bool finished = false;
    do {
        if (!finished)
            finished = WaitForSingleObject(pi.hProcess, 60) == WAIT_OBJECT_0;
        else
            Sleep(45);
        state = InstanceGate::windowStatus();
        const auto mode = state.value("state", "");
        if (!installed.empty() && state.value("version", "") != CUEFRAME_VERSION)
            continue;
        if (!bubble) {
            if (blocked(mode))
                return {{"state", "protected"}, {"window", state}};
            if (state.contains("tools") && state.at("tools").value(view, false))
                return {{"state", "opened"}, {"window", state}};
            continue;
        }
        if (mode == "closed" || mode == "launching" || mode == "selecting")
            continue;
        if (mode == "recording" || mode == "paused" || mode == "saving" || mode == "reviewing" || mode == "capture") {
            if (finished)
                return {{"state", mode}, {"window", state}};
            continue;
        }
        // A pre-upgrade owner may still be displaying its old floating window.
        const bool resident = (mode == "bubble" || mode == "board") && state.contains("tools");
        if ((resident || mode == "protected") && state.value("visible", false) && state.value("onScreen", false) &&
            !state.value("minimized", false) && !state.value("cloaked", false))
            return {{"state", mode == "protected" ? "protected" : "opened"}, {"window", state}};
    } while (GetTickCount64() < until);
    throw std::runtime_error("未能确认 CueFrame 窗口已显示，请检查 CueFrame 状态");
}
static json openPanel(const string& mode, const json& args) {
    string id = token();
    json init = {{"state", "pending"}, {"mode", mode}};
    if (args.contains("settings"))
        init["settings"] = Settings::parse(args.at("settings")).serialize();
    writeFile(receipt(id), init.dump());
    auto pi = launchStudio(L" --panel " + wide(id));
    CloseHandle(pi.hProcess);
    return {{"id", id}, {"state", "pending"}};
}
static json appTool(const char* name, const char* doc, json props, json required = json::array(),
                    bool write = false) {
    return {{"name", name},
            {"description", doc},
            {"inputSchema",
             {{"type", "object"}, {"properties", props}, {"required", required}, {"additionalProperties", false}}},
            {"annotations", {{"readOnlyHint", !write}, {"destructiveHint", false}, {"openWorldHint", false}}},
            {"_meta", {{"ui", {{"visibility", json::array({"app"})}}}}}};
}
static json tools() {
    json none = json::object(), schema = {{"type", "object"}, {"properties", none}, {"additionalProperties", false}};
    json read = {{"readOnlyHint", true}, {"destructiveHint", false}, {"openWorldHint", false}};
    json meta = {{"ui", {{"resourceUri", uiUri}, {"visibility", json::array({"app", "model"})}}},
                 {"openai/ui", {{"entrypoints", json::array({json{{"type", "thread"}}})}}},
                 {"openai/outputTemplate", uiUri}};
    json idProp = {{"id", {{"type", "string"}, {"pattern", "^[0-9a-f]{32}$"}}}};
    json ackProp = idProp;
    ackProp["name"] = {{"type", "string"}};
    auto list = json::array(
        {json{{"name", "cueframe_panel"},
              {"title", "CueFrame"},
              {"description", "Show the embedded panel in MCP Apps hosts. For other clients use cueframe_open. "
                              "Captures copy PNG images or MP4 files. The user chooses "
                              "whether to share from history."},
              {"inputSchema", schema},
              {"annotations", read},
              {"_meta", meta}},
         json{{"name", "cueframe_open"},
              {"title", "打开 CueFrame"},
              {"description",
               "Show the resident CueFrame toolbar (view=bubble, default; window is an alias). Use view=settings "
               "for preferences and microphone tests, history for local media or board for the reference board. "
               "Does not capture or share media automatically."},
              {"inputSchema",
               {{"type", "object"},
                {"properties", {{"view", {{"type", "string"},
                                          {"enum", json::array({"window", "bubble", "board", "settings", "history"})}}}}},
                {"additionalProperties", false}}},
              {"annotations", {{"readOnlyHint", false}, {"destructiveHint", false}, {"openWorldHint", false}}},
              {"_meta", {{"ui", {{"visibility", json::array({"app", "model"})}}}}}},
         appTool(
             "cueframe_launch", "Open the local recorder for this conversation panel.",
             {{"mode", {{"type", "string"}, {"enum", json::array({"shot", "video", "home", "settings", "history"})}}},
              {"settings", {{"type", "object"}}}},
             json::array({"mode"}), true),
         appTool("cueframe_collect",
                 "Check only this capture ticket. A file is returned only after the user chooses it.", idProp,
                 json::array({"id"})),
         appTool("cueframe_ack", "Acknowledge a specific selection after insertion.", ackProp,
                 json::array({"id", "name"}), true),
         appTool("cueframe_detach", "Detach this panel without sending any message.", idProp, json::array({"id"}),
                 true)});
    auto management = managementTools();
    list.insert(list.end(), management.begin(), management.end());
    return list;
}
static json invoke(string name, const json& args) {
    json body = json::object();
    string description = "完成";
    if (name == "cueframe_panel") {
        description = "CueFrame 已就绪。";
        body["panel"] = true;
    } else if (name == "cueframe_open") {
        const auto view = args.value("view", "bubble");
        body = openLauncher(view);
        auto state = body.at("state").get<string>();
        if (state == "opened")
            description = view == "board"      ? "CueFrame 参考画板已显示。"
                          : view == "settings" ? "CueFrame 设置已显示。"
                          : view == "history"  ? "CueFrame 本地素材已显示。"
                                               : "CueFrame 气泡已显示。";
        else if (state == "reviewing")
            description = "已找回上次的选区，请在 CueFrame 窗口选择继续或放弃。";
        else if (state == "recording" || state == "paused")
            description = "已找回录制工具条，录制状态没有改变。";
        else if (state == "saving")
            description = "CueFrame 正在保存，完成后会自动复制。";
        else if (state == "protected")
            description = "保留了当前操作，请先处理 CueFrame 窗口中的内容。";
        else if (body.value("toolbarRaised", false))
            description = "已找回旧版选区的工具条。处理当前选区后即可打开气泡。";
        else
            description = "还有一个选区未处理，完成后即可返回气泡。";
    } else if (name == "cueframe_launch") {
        string mode = args.value("mode", "");
        if (mode != "shot" && mode != "video" && mode != "home" && mode != "settings" && mode != "history")
            throw std::runtime_error("请选择采集方式");
        json clean = args;
        if (clean.contains("settings"))
            clean["settings"]["device"] = Settings::parse(readJson(data() / L"settings.json")).device;
        body = openPanel(mode, clean);
    } else if (name == "cueframe_detach") {
        closePanel(args.value("id", ""));
        body["state"] = "closed";
    } else if (name == "cueframe_collect" || name == "cueframe_ack") {
        auto path = receipt(args.value("id", ""));
        auto record = readJson(path);
        string state = record.value("state", "expired");
        if (state == "selected" && record.value("expires", int64_t(0)) < unixSeconds())
            state = "expired";
        if (state == "selected") {
            auto file = clips() / wide(record.value("name", ""));
            if (!isClip(file))
                throw std::runtime_error("该素材已被移走，请在 CueFrame 中重新选择");
            if (name == "cueframe_ack") {
                if (record.at("name") != args.value("name", ""))
                    throw std::runtime_error("素材不匹配");
                state = "delivered";
                writeFile(path, json{{"state", state}, {"name", record.at("name")}}.dump());
            } else {
                body["name"] = utf8(file.filename().native());
                body["prompt"] = message(file);
                body["bytes"] = fs::file_size(file);
                if (file.extension() == L".png" && fs::file_size(file) < 768 * 1024)
                    body["image"] = base64(readFile(file));
            }
        }
        body["state"] = state;
    } else {
        body = manage(name, args);
        description = body.dump(-1, ' ', false, json::error_handler_t::replace);
    }
    if (name == "cueframe_ack" && body.value("state", "") != "delivered")
        throw std::runtime_error("回执已失效");
    return {{"content", json::array({json{{"type", "text"}, {"text", description}}})}, {"structuredContent", body}};
}
static json respond(const json& request) {
    string method = request.value("method", "");
    auto params = request.value("params", json::object());
    json reply = {{"jsonrpc", "2.0"}, {"id", request.at("id")}};
    auto& r = reply["result"];
    r = json::object();
    if (method == "initialize") {
        string version = params.value("protocolVersion", "2025-11-25");
        if (version != "2024-11-05" && version != "2025-03-26" && version != "2025-06-18" && version != "2025-11-25")
            version = "2025-11-25";
        r = {{"protocolVersion", version},
             {"capabilities", {{"tools", json::object()}, {"resources", json::object()}}},
             {"serverInfo", {{"name", "cueframe"}, {"title", "CueFrame"}, {"version", CUEFRAME_VERSION}}}};
    } else if (method == "tools/list")
        r["tools"] = tools();
    else if (method == "tools/call") {
        try {
            r = invoke(params.value("name", ""), params.value("arguments", json::object()));
        } catch (const std::exception& e) {
            r = {{"isError", true}, {"content", json::array({json{{"type", "text"}, {"text", e.what()}}})}};
        }
    } else if (method == "resources/list") {
        r["resources"] = json::array({json{{"uri", uiUri}, {"name", "CueFrame"}, {"mimeType", mime}}});
    } else if (method == "resources/templates/list")
        r["resourceTemplates"] = json::array();
    else if (method == "resources/read" && params.value("uri", "") == uiUri) {
        r["contents"] = json::array({json{{"uri", uiUri},
                                          {"mimeType", mime},
                                          {"text", packageHtml()},
                                          {"_meta", {{"ui", {{"prefersBorder", false}}}}}}});
    } else if (method != "ping") {
        reply.erase("result");
        reply["error"] = {{"code", -32601}, {"message", "Method not found"}};
    }
    return reply;
}
int serve() {
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE), output = GetStdHandle(STD_OUTPUT_HANDLE);
    string buffer;
    char block[16384];
    DWORD bytes = 0;
    while (ReadFile(input, block, sizeof(block), &bytes, nullptr) && bytes) {
        buffer.append(block, bytes);
        if (buffer.size() > 8 * 1024 * 1024)
            return 2;
        size_t pos = 0;
        while ((pos = buffer.find('\n')) != string::npos) {
            auto j = json::parse(buffer.substr(0, pos), nullptr, false);
            buffer.erase(0, pos + 1);
            if (!j.is_object() || !j.contains("id") || !j.contains("method"))
                continue;
            string line;
            try {
                line = respond(j).dump(-1, ' ', false, json::error_handler_t::replace);
            } catch (...) {
                line = json{{"jsonrpc", "2.0"},
                            {"id", j["id"]},
                            {"error", {{"code", -32602}, {"message", "Invalid request"}}}}
                           .dump();
            }
            line.push_back('\n');
            DWORD written = 0;
            for (size_t offset = 0; offset < line.size(); offset += written)
                if (!WriteFile(output, line.data() + offset, DWORD(line.size() - offset), &written, nullptr) ||
                    !written)
                    return 0;
        }
    }
    return 0;
}
} // namespace cf

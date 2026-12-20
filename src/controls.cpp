#include "controls.h"
#include "instance.h"
#include "plugin.h"
#include "keys.h"
#include "storage.h"
#include "version.h"
#include "update.h"
#include "desktop_install.h"
#include <charconv>
#include <wincrypt.h>
namespace cf {
namespace {
constexpr std::array actions{"screenshot", "record", "freeze", "pause", "finish", "draw", "recognize"};
static_assert(actions.size() == Bindings{}.size());
constexpr std::array<const char*, 11> preferences{"fps", "quality", "maxEdge", "gain",   "systemVolume", "enhance",
                                                  "mic", "system",  "cursor",  "follow", "retentionDays"};
template <size_t N>
string choiceText(const std::array<int, N>& values) {
    string text;
    for (int value : values) {
        if (!text.empty())
            text += '/';
        text += std::to_string(value);
    }
    return text;
}
void expect(bool condition, const char* error) {
    if (!condition)
        throw std::runtime_error(error);
}
void fields(const json& args, std::initializer_list<std::string_view> names) {
    expect(args.is_object(), "参数应为对象");
    for (const auto& [key, value] : args.items())
        expect(std::find(names.begin(), names.end(), key) != names.end(), "未知参数");
}
int integer(const string& text) {
    int value{};
    auto end = text.data() + text.size();
    auto r = std::from_chars(text.data(), end, value);
    expect(r.ec == std::errc{} && r.ptr == end, "请输入整数");
    return value;
}
Binding binding(string label) {
    Binding result{};
    if (label.empty())
        return result;
    expect(label.size() < 40, "组合键过长");
    for (auto& c : label)
        if (c >= 'a' && c <= 'z')
            c -= 'a' - 'A';
    for (size_t i = 0;;) {
        auto plus = label.find('+', i);
        auto part = label.substr(i, plus - i);
        expect(!part.empty(), "组合键格式不正确");
        if (plus == string::npos) {
            if (part.size() == 1)
                result.vk = static_cast<unsigned char>(part[0]);
            else if (part[0] == 'F') {
                int f = integer(part.substr(1));
                expect(f >= 1 && f <= 24, "功能键范围为 F1 到 F24");
                result.vk = VK_F1 + f - 1;
            } else
                throw std::runtime_error("请使用字母、数字或功能键");
            break;
        }
        UINT m = part == "CTRL" ? MOD_CONTROL : part == "ALT" ? MOD_ALT : part == "SHIFT" ? MOD_SHIFT : 0;
        expect(m && !(result.flags & m), "组合键含重复或未知修饰键");
        result.flags |= m;
        i = plus + 1;
    }
    return result;
}
json shortcutMap(const Bindings& list) {
    json obj = json::object();
    for (size_t i = 0; i < actions.size(); ++i)
        obj[actions[i]] = utf8(list[i].caption());
    return obj;
}
json status() {
    auto prefs = Settings::parse(readJson(data() / L"settings.json")).serialize();
    prefs.erase("device");
    prefs["retentionDays"] = retentionDays();
    auto hotkeys = getBindings();
    auto window = InstanceGate::windowStatus();
    return {{"version", CUEFRAME_VERSION},
            {"window", window},
            {"settings", prefs},
            {"keys", shortcuts(hotkeys)},
            {"hotkeys", shortcutMap(hotkeys)},
            {"running", window.at("state") != "closed"}};
}
json setPreference(const json& args) {
    fields(args, {"key", "value"});
    auto key = args.at("key").get<string>();
    const auto& value = args.at("value");
    expect(std::find(preferences.begin(), preferences.end(), key) != preferences.end(), "未知录制设置");
    {
        LocalGuard guard(L"Local\\CueFrame.Preferences.1");
        const auto path = data() / L"settings.json";
        if (key == "retentionDays") {
            expect(value.is_number_integer() && value >= 1 && value <= 90, "无效的保留天数");
            retentionDays(value.get<int>());
        } else {
            auto saved = Settings::parse(readJson(path)).serialize();
            expect(saved.at(key).is_boolean() ? value.is_boolean() : value.is_number_integer(), "设置值类型不正确");
            saved[key] = value;
            expect(Settings::parse(saved).serialize().at(key) == value, "设置值超出可选范围");
            writeFile(path, saved.dump(2));
        }
    }
    return {{"key", key}, {"value", value}, {"desktop", InstanceGate::notify(InstanceGate::preferencesChanged)}};
}
json changeShortcut(const json& args) {
    fields(args, {"action", "binding"});
    auto a = args.at("action").get<string>();
    auto i = std::find(actions.begin(), actions.end(), a);
    expect(i != actions.end(), "未知快捷键动作");
    auto keys = getBindings();
    int slot = int(i - actions.begin());
    auto input = binding(args.at("binding").get<string>());
    MSG message{};
    PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
    updateBinding(nullptr, keys, slot, input);
    return {{"action", a},
            {"binding", utf8(keys[slot].caption())},
            {"desktop", InstanceGate::notify(InstanceGate::keysChanged)}};
}
struct Item {
    fs::path path;
    string name;
    Retention meta;
    uint64_t bytes;
    bool pinned() const { return meta.life != Life::expiring; }
};
Item item(const fs::path& p) {
    expect(isClip(p), "素材已移走或文件名不正确");
    return {p, utf8(p.filename().native()), lookup(p), fs::file_size(p)};
}
vector<Item> savedItems() {
    vector<Item> result;
    for (const auto& e : fs::directory_iterator(clips())) {
        if (!isClip(e.path()))
            continue;
        result.push_back(item(e.path()));
    }
    std::sort(result.begin(), result.end(), [](auto& a, auto& b) { return a.name > b.name; });
    return result;
}
json listHistory(const json& args) {
    fields(args, {"limit", "offset"});
    auto limit = args.value("limit", 30), offset = args.value("offset", 0);
    expect(limit >= 1 && limit <= 100 && offset >= 0, "limit 应为 1 到 100，offset 应为非负数");
    const auto history = savedItems();
    json items = json::array();
    for (size_t i = size_t(offset); i < history.size() && items.size() < size_t(limit); ++i) {
        const auto& c = history[i];
        items.push_back({{"name", c.name},
                         {"bytes", c.bytes},
                         {"pinned", c.pinned()},
                         {"expires", c.meta.expires},
                         {"legacy", c.meta.life == Life::unmanaged}});
    }
    return {{"total", history.size()}, {"items", items}};
}
// A preview token covers the sorted names, file identities, retention states
// and filters. It is recomputed, never stored. Changed previews fail closed.
string digest(const string& text) {
    BYTE hash[32]{};
    DWORD bytes = sizeof(hash);
    expect(CryptHashCertificate2(L"SHA256", 0, nullptr, reinterpret_cast<const BYTE*>(text.data()),
                                 DWORD(text.size()), hash, &bytes) &&
               bytes == sizeof(hash),
           "无法确认清理范围");
    constexpr char hex[] = "0123456789abcdef";
    string out;
    for (int i = 0; i < 16; ++i) {
        out += hex[hash[i] >> 4];
        out += hex[hash[i] & 15];
    }
    return out;
}
// Desktop and CLI share the same snapshot and deletion checks. Only an
// external request needs to coordinate with the window via IPC.
json removeItems(vector<Item> candidates, const json& args, bool external) {
    const auto op = args.at("action").get<string>();
    bool expired = args.value("expiredOnly", false), includePinned = args.value("includePinned", false);
    expect(!expired || !includePinned, "仅清理过期项不能同时包含固定项");
    auto when = unixSeconds();
    vector<Item> plan;
    uint64_t bytes = 0;
    size_t protectedCount = 0;
    string basis = op + (expired ? "/expired" : "/all") + (includePinned ? "/pinned" : "/normal");
    json sample = json::array();
    for (auto& c : candidates) {
        if (c.pinned() && !includePinned) {
            ++protectedCount;
            continue;
        }
        if (expired && c.meta.expires > when)
            continue;
        expect(!c.meta.revision.empty(), "有文件正在使用，请稍后重试");
        basis += "\n" + c.name + ":" + c.meta.revision;
        if (sample.size() < 10)
            sample.push_back(c.name);
        bytes += c.bytes;
        plan.push_back(std::move(c));
    }
    auto token = digest(basis);
    json result = {{"count", plan.size()},
                   {"bytes", bytes},
                   {"protected", protectedCount},
                   {"sample", sample},
                   {"preview", !args.contains("apply")}};
    if (!args.contains("apply")) {
        if (!plan.empty())
            result["token"] = token;
        return result;
    }
    expect(!plan.empty() && args.at("apply") == token, "清理范围有变动，请重新预览");
    if (external)
        expect(InstanceGate::notify(InstanceGate::checkHistory) != "busy", "正在确认素材，请稍后再试");
    json failed = json::array();
    for (auto& c : plan) {
        try {
            editSaved(c.path, c.meta.revision, SavedAction::erase);
        } catch (const std::exception& e) {
            failed.push_back({{"name", c.name}, {"error", e.what()}});
        }
    }
    result["deleted"] = plan.size() - failed.size();
    result["failed"] = failed;
    if (external)
        result["desktop"] = InstanceGate::notify(InstanceGate::historyChanged);
    return result;
}
json changeHistory(const json& args) {
    const auto op = args.at("action").get<string>();
    if (op == "pin" || op == "unpin") {
        fields(args, {"action", "name"});
        auto c = item(clips() / wide(args.at("name").get<string>()));
        bool pin = op == "pin";
        if (pin != c.pinned())
            editSaved(c.path, c.meta.revision, pin ? SavedAction::pin : SavedAction::unpin);
        auto after = lookup(c.path);
        return {{"name", c.name},
                {"pinned", after.life != Life::expiring},
                {"expires", after.expires},
                {"desktop", InstanceGate::notify(InstanceGate::historyChanged)}};
    }
    expect(op == "clean" || op == "delete", "未知历史操作");
    vector<Item> candidates;
    if (op == "delete") {
        fields(args, {"action", "name", "includePinned", "apply"});
        candidates.push_back(item(clips() / wide(args.at("name").get<string>())));
    } else {
        fields(args, {"action", "expiredOnly", "includePinned", "apply"});
        candidates = savedItems();
    }
    return removeItems(std::move(candidates), args, true);
}
json mediaInfo(const Item& item) {
    const bool draft = item.meta.life == Life::draft;
    return {
        {"name", item.name},
        {"bytes", item.bytes},
        {"video", item.path.extension() == L".mp4"},
        {"draft", draft},
        {"expires", item.meta.expires},
        {"pinned", !draft && item.pinned()},
        {"revision", item.meta.revision},
        {"url", string(draft ? "https://drafts.cueframe.invalid/" : "https://clips.cueframe.invalid/") + item.name}};
}
} // namespace
json clipInfo(const fs::path& path) {
    return mediaInfo({path, utf8(path.filename().native()), lookup(path), fs::file_size(path)});
}
json desktopHistory() {
    auto records = savedItems();
    json entries = json::array();
    for (const auto& record : records)
        entries.push_back(mediaInfo(record));
    auto cleanup = removeItems(std::move(records), {{"action", "clean"}}, false);
    cleanup.erase("sample");
    return {{"items", std::move(entries)}, {"cleanup", std::move(cleanup)}};
}
json cleanUnpinned(const string& previewToken) {
    // No filenames, scope or includePinned flag come from the WebView.
    return removeItems(savedItems(), {{"action", "clean"}, {"apply", previewToken}}, false);
}
json manage(const string& name, const json& args) {
    if (name == "cueframe_check_update") {
        fields(args, {});
        return updates::checkLatest();
    }
    if (name == "cueframe_settings") {
        fields(args, {});
        return status();
    }
    if (name == "cueframe_set_hotkey")
        return changeShortcut(args);
    if (name == "cueframe_set_preference")
        return setPreference(args);
    if (name == "cueframe_history")
        return listHistory(args);
    if (name == "cueframe_manage_history")
        return changeHistory(args);
    throw std::runtime_error("未知管理命令");
}

json managementTools() {
    json result = json::array();
    auto add = [&](const char* name, const char* title, const char* usage, json props, json required, bool read,
                   bool destructive = false) {
        result.push_back(
            {{"name", name},
             {"title", title},
             {"description", usage},
             {"inputSchema",
              {{"type", "object"}, {"properties", props}, {"required", required}, {"additionalProperties", false}}},
             {"annotations", {{"readOnlyHint", read}, {"destructiveHint", destructive}, {"openWorldHint", false}}}});
    };
    add("cueframe_settings", "查看 CueFrame 设置",
        "Read local recording settings, hotkeys and app status. No device IDs.", json::object(), json::array(), true);
    result.back()["_meta"] = {{"ui", {{"visibility", json::array({"app", "model"})}}}};
    add("cueframe_check_update", "检查 CueFrame 更新",
        "Check GitHub stable and opted-in local development builds. Does not install or restart.", json::object(),
        json::array(), true);
    result.back()["annotations"]["openWorldHint"] = true;
    add("cueframe_set_hotkey", "更改 CueFrame 快捷键",
        "Set one shortcut by action. Use Ctrl+Alt+J or F1-F24 except F12. "
        "The recognize action checks the clipboard for a video link when pressed. "
        "An empty binding explicitly clears it. Setting a shortcut never starts capture or reads the clipboard.",
        {{"action", {{"type", "string"}, {"enum", actions}}}, {"binding", {{"type", "string"}}}},
        json::array({"action", "binding"}), false);
    const string preferenceDescription =
        "Change one local preference for future captures. fps " + choiceText(fpsChoices) +
        ", quality 0..2, maxEdge " + choiceText(maxEdgeChoices) +
        ", gain 0..30 dB, systemVolume 0..100, retentionDays 1/3/7/14/30/90. "
        "Other options are booleans. Does not activate any devices or record.";
    add("cueframe_set_preference", "更改 CueFrame 设置", preferenceDescription.c_str(),
        {{"key", {{"type", "string"}, {"enum", preferences}}},
         {"value", {{"anyOf", json::array({json{{"type", "integer"}}, json{{"type", "boolean"}}})}}}},
        json::array({"key", "value"}), false);
    add("cueframe_history", "查看 CueFrame 历史",
        "List local saved clip metadata only when requested. No draft or media bytes. "
        "Expiry is in Unix seconds. Use the exact name to manage an item.",
        {{"limit", {{"type", "integer"}, {"minimum", 1}, {"maximum", 100}}},
         {"offset", {{"type", "integer"}, {"minimum", 0}}}},
        json::array(), true);
    add("cueframe_manage_history", "管理 CueFrame 历史",
        "Pin or unpin by exact name. Delete one name or clean saved history. "
        "For delete/clean, omit apply to preview. To execute an authorized removal, repeat the same options and set "
        "apply to the returned token. Pinned and legacy items are excluded unless includePinned is explicitly "
        "requested. "
        "Drafts are always excluded. Check deleted and failed.",
        {{"action", {{"type", "string"}, {"enum", {"pin", "unpin", "delete", "clean"}}}},
         {"name", {{"type", "string"}}},
         {"expiredOnly", {{"type", "boolean"}}},
         {"includePinned", {{"type", "boolean"}}},
         {"apply", {{"type", "string"}, {"pattern", "^[0-9a-f]{32}$"}}}},
        json::array({"action"}), false, true);
    return result;
}
namespace {
json dispatchCLI(const vector<string>& a) {
    if (a.empty() || a[0] == "help" || a[0] == "--help")
        return {{"version", CUEFRAME_VERSION},
                {"commands",
                 {"install", "mcp-config", "status", "open [bubble|settings|history|board|window]", "update check",
                  "hotkeys list", "hotkeys set ACTION Ctrl+Alt+J",
                  "hotkeys clear ACTION", "settings get", "settings set KEY VALUE",
                  "history list [--limit N] [--offset N]", "history pin NAME", "history unpin NAME",
                  "history delete NAME [--include-pinned] [--apply TOKEN]",
                  "history clean [--expired | --include-pinned] [--apply TOKEN]"}},
                {"actions", actions},
                {"preferences", preferences}};
    if (a == vector<string>{"install"})
        return installDesktop();
    if (a == vector<string>{"mcp-config"})
        return mcpConfig(executable());
    if (a[0] == "open" && a.size() <= 2)
        return openLauncher(a.size() == 1 ? "bubble" : a.back());
    if (a == vector<string>{"update", "check"})
        return updates::checkLatest();
    if (a == vector<string>{"status"} || a == vector<string>{"settings", "get"})
        return status();
    if (a == vector<string>{"hotkeys", "list"})
        return {{"hotkeys", shortcutMap(getBindings())}};
    if (a[0] == "hotkeys" && ((a.size() == 4 && a[1] == "set") || (a.size() == 3 && a[1] == "clear")))
        return changeShortcut({{"action", a[2]}, {"binding", a[1] == "clear" ? "" : a[3]}});
    if (a.size() == 4 && a[0] == "settings" && a[1] == "set") {
        json v = json::parse(a[3], nullptr, false);
        expect(!v.is_discarded(), "设置值必须为整数、true 或 false");
        return setPreference({{"key", a[2]}, {"value", v}});
    }
    if (a[0] == "history" && a.size() >= 2) {
        json args = json::object();
        size_t i = 2;
        if (a[1] != "list")
            args["action"] = a[1];
        if (a[1] == "pin" || a[1] == "unpin" || a[1] == "delete") {
            expect(i < a.size(), "需要指定素材文件名");
            args["name"] = a[i++];
        }
        while (i < a.size()) {
            auto flag = a[i++];
            if (flag == "--expired")
                args["expiredOnly"] = true;
            else if (flag == "--include-pinned")
                args["includePinned"] = true;
            else if (flag == "--apply" && i < a.size())
                args["apply"] = a[i++];
            else if ((flag == "--limit" || flag == "--offset") && i < a.size())
                args[flag.substr(2)] = integer(a[i++]);
            else
                throw std::runtime_error("无法识别参数，请查看 --cli help");
        }
        return a[1] == "list" ? listHistory(args) : changeHistory(args);
    }
    throw std::runtime_error("无法识别命令，请查看 --cli help");
}
} // namespace
int cli(const vector<string>& args) {
    json output;
    int code = 0;
    try {
        output = dispatchCLI(args);
        code = output.contains("failed") && !output.at("failed").empty() ? 1 : 0;
    } catch (const std::exception& e) {
        output = {{"error", e.what()}};
        code = 2;
    }
    output["ok"] = code == 0;
    auto text = output.dump(-1, ' ', true, json::error_handler_t::replace) + '\n';
    DWORD n = 0;
    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text.data(), DWORD(text.size()), &n, nullptr) || n != text.size())
        return 3;
    return code;
}
} // namespace cf

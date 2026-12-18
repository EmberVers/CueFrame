#include "desktop_install.h"
#include "instance.h"
#include "package_files.h"
#include "plugin.h"
#include "update.h"
#include "version.h"
#include <WebView2.h>

namespace cf {
json mcpConfig(const fs::path& binary) {
    return {{"mcpServers", {{"cueframe", {{"command", utf8(binary.native())}, {"args", json::array({"--mcp"})}}}}}};
}

namespace {
constexpr auto relativeExe = L"plugin\\bin\\CueFrame.exe";
constexpr auto broken = "安装包不完整，请从 CueFrame 正式发布页重新下载并完整解压";
constexpr auto collision = "安装位置已有其他文件，未覆盖现有内容";
constexpr size_t maxEntry = 16 * 1024 * 1024;

bool plain(const fs::path& path) {
    auto flags = GetFileAttributesW(path.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_REPARSE_POINT);
}
fs::path known(REFKNOWNFOLDERID id) {
    PWSTR value{};
    check(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &value), "无法打开当前用户的程序目录");
    fs::path result(value);
    CoTaskMemFree(value);
    return result;
}
void requireIdle(const json& window) {
    auto state = window.value("state", "");
    if (window.contains("observer") ||
        (state != "closed" && state != "bubble" && state != "window" && state != "tray"))
        throw std::runtime_error("请先完成 CueFrame 中的操作，再重新运行安装程序");
    if (updates::versionNumber(window.value("version", "")) > updates::versionNumber(CUEFRAME_VERSION))
        throw std::runtime_error("已有更新的 CueFrame 正在运行");
}
struct Cleanup {
    fs::path path;
    ~Cleanup() {
        std::error_code ec;
        if (!path.empty() && plain(path))
            fs::remove_all(path, ec);
    }
};
// Install only the release allowlist. Never replace a running binary or copy a checkout's private assets.
fs::path deploy(const fs::path& source, const fs::path& home) {
    const auto manifest = readJson(source / "plugin/plugin.json");
    if (manifest.value("name", "") != "cueframe" || manifest.value("version", "") != CUEFRAME_VERSION)
        throw std::runtime_error(broken);
    fs::create_directories(home);
    if (!plain(home))
        throw std::runtime_error(collision);
    const auto target = home / CUEFRAME_VERSION;
    const bool existing = fs::exists(target);
    if (existing && !plain(target))
        throw std::runtime_error(collision);
    Cleanup stage;
    if (!existing) {
        auto temp = home / token();
        if (!fs::create_directory(temp))
            throw std::runtime_error("无法创建安装目录");
        stage.path = temp;
    }
    for (const auto name : updates::packageFiles) {
        const auto from = source / name;
        auto to = existing ? target : stage.path;
        for (const auto& part : fs::path(name)) {
            to /= part;
            if (existing && !plain(to))
                throw std::runtime_error(collision);
        }
        const auto bytes = readFile(from, maxEntry);
        if (bytes.empty() || !plain(from))
            throw std::runtime_error(broken);
        if (!existing) {
            fs::create_directories(to.parent_path());
            fs::copy_file(from, to);
        }
        if (readFile(to, maxEntry) != bytes)
            throw std::runtime_error(existing ? collision : broken);
    }
    if (!existing) {
        fs::rename(stage.path, target);
        stage.path.clear();
    }
    return target / relativeExe;
}

ComPtr<IShellLinkW> linkObject() {
    ComPtr<IShellLinkW> link;
    check(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)), "无法访问开始菜单");
    return link;
}
fs::path linkTarget(const fs::path& shortcut) {
    auto link = linkObject();
    ComPtr<IPersistFile> persisted;
    check(link.As(&persisted), "无法读取快捷方式");
    check(persisted->Load(shortcut.c_str(), STGM_READ), "无法读取已有快捷方式");
    wchar_t target[32768]{};
    check(link->GetPath(target, int(std::size(target)), nullptr, SLGP_RAWPATH), "无法读取快捷方式目标");
    return target;
}

bool ownDesktopPath(const fs::path& path, const fs::path& home) {
    auto folder = path.parent_path().parent_path().parent_path();
    std::error_code ec;
    return updates::versionNumber(utf8(folder.filename().native())) && path == folder / relativeExe &&
           (folder.parent_path() == home || fs::equivalent(folder.parent_path(), home, ec));
}
void checkExisting(const fs::path& home, const fs::path& shortcut) {
    const auto config = home / "cueframe.mcp.json";
    if (fs::exists(home) && !plain(home))
        throw std::runtime_error(collision);
    if (fs::exists(config)) {
        if (!plain(config))
            throw std::runtime_error(collision);
        auto saved = readJson(config);
        const auto key = json::json_pointer("/mcpServers/cueframe/command");
        if (!saved.contains(key) || !saved.at(key).is_string())
            throw std::runtime_error(collision);
        auto command = fs::path(wide(saved.at(key).get<string>()));
        if (!ownDesktopPath(command, home) || saved != mcpConfig(command))
            throw std::runtime_error(collision);
        auto v = command.parent_path().parent_path().parent_path().filename();
        if (updates::versionNumber(utf8(v.native())) > updates::versionNumber(CUEFRAME_VERSION))
            throw std::runtime_error("已安装更新的 CueFrame");
    }
    if (fs::exists(shortcut)) {
        if (!plain(shortcut))
            throw std::runtime_error(collision);
        auto existing = linkTarget(shortcut);
        auto plugin = existing.parent_path().parent_path();
        bool codex = plugin.parent_path().filename() == "cueframe" &&
                     plugin.parent_path().parent_path().filename() == "cueframe-local" &&
                     existing == plugin / "bin/CueFrame.exe";
        if (!ownDesktopPath(existing, home) && !codex)
            throw std::runtime_error("开始菜单里已有同名快捷方式，未覆盖");
    }
}
void registerDesktop(const fs::path& exe, const fs::path& shortcut, const fs::path& config) {
    auto link = linkObject();
    check(link->SetPath(exe.c_str()), "无法设置启动路径");
    check(link->SetWorkingDirectory(exe.parent_path().parent_path().c_str()), "无法设置工作目录");
    check(link->SetDescription(L"CueFrame"), "无法设置快捷方式");
    ComPtr<IPersistFile> file;
    check(link.As(&file), "无法创建快捷方式");
    Cleanup temp{shortcut.parent_path() / (token() + ".lnk")};
    check(file->Save(temp.path.c_str(), FALSE), "无法保存开始菜单快捷方式");
    file.Reset();
    link.Reset();
    // Shell links can expand short names or change the casing of the path.
    if (!fs::equivalent(linkTarget(temp.path), exe))
        throw std::runtime_error("开始菜单入口目标不一致");
    if (!MoveFileExW(temp.path.c_str(), shortcut.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        check(HRESULT_FROM_WIN32(GetLastError()), "无法更新开始菜单入口");
    temp.path.clear();
    writeFile(config, mcpConfig(exe).dump(2));
}

} // namespace

static json setup(const fs::path& source, const fs::path& home, const fs::path& shortcut,
                  const std::function<json(const fs::path&)>& launch) {
    checkExisting(home, shortcut);
    const auto binary = deploy(source, home);
    const auto window = launch(binary);
    if (window.value("state", "") != "bubble" || window.value("version", "") != CUEFRAME_VERSION ||
        !window.value("visible", false) || !window.value("onScreen", false) || window.value("minimized", false) ||
        window.value("cloaked", false))
        throw std::runtime_error("未能确认新版气泡已显示，原入口已保留");
    const auto config = home / "cueframe.mcp.json";
    registerDesktop(binary, shortcut, config);
    return {{"version", CUEFRAME_VERSION},
            {"window", window},
            {"executable", utf8(binary.native())},
            {"shortcut", utf8(shortcut.native())},
            {"mcpConfig", utf8(config.native())}};
}

#ifdef CUEFRAME_CHECKS
json installFixture(const fs::path& source, const fs::path& home, const fs::path& shortcut, const json& before,
                    const json& after) {
    requireIdle(before);
    auto receipt = setup(source, home, shortcut, [&](const auto&) { return after; });
    if (!fs::equivalent(linkTarget(shortcut), wide(receipt.at("executable").get<string>())))
        throw std::runtime_error("Shortcut mismatch");
    return receipt;
}
#endif

json installDesktop() {
#ifdef CUEFRAME_CHECKS
    throw std::runtime_error("测试程序不能安装到真实桌面");
#else
    LocalGuard lock(L"Local\\CueFrame.Install.1");
    Runtime runtime;
    LPWSTR version{};
    auto hr = GetAvailableCoreWebView2BrowserVersionString(nullptr, &version);
    CoTaskMemFree(version);
    check(hr, "请先安装或修复 Microsoft Edge WebView2 Runtime");
    requireIdle(InstanceGate::windowStatus());
    return setup(root().parent_path(), known(FOLDERID_UserProgramFiles) / "CueFrame",
                 known(FOLDERID_Programs) / "CueFrame.lnk", [](const fs::path& binary) {
                     requireIdle(InstanceGate::windowStatus());
                     auto launched = openLauncher("bubble", binary);
                     return launched.at("window");
                 });
#endif
}
} // namespace cf

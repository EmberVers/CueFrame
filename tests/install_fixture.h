#pragma once
#include "desktop_install.h"
#include "fixtures.h"
#include "version.h"

namespace cf {
// Supply only the window observation. Exercise the real copy, COM shell link
// and agent configuration in a scratch directory, never the user's Start menu.
inline void checkInstall(const fs::path& source) {
    const auto temp = fs::temp_directory_path() / token();
    require(fs::create_directory(temp), "installer fixture could not create a private folder");
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{temp};
    auto hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    check(hr, "fixture COM init");
    struct Apartment {
        ~Apartment() { CoUninitialize(); }
    } apartment;
    const auto home = temp / L"测试 Programs" / "CueFrame";
    const auto menu = temp / "CueFrame.lnk";
    const auto config = home / "cueframe.mcp.json";
    const json closed{{"state", "closed"}};
    const json ready{{"state", "bubble"}, {"visible", true}, {"onScreen", true}, {"version", CUEFRAME_VERSION}};
    auto refuses = [&](const json& before, const json& after) {
        try {
            installFixture(source, home, menu, before, after);
            return false;
        } catch (const std::exception&) {
            return true;
        }
    };
    for (const auto state : {"recording", "paused", "saving", "protected", "selecting", "ready", "reviewing"})
        require(refuses(json{{"state", state}}, ready), "busy user interrupted by installer");
    require(refuses(json{{"state", "bubble"}, {"observer", {{"state", "recording"}}}}, ready) &&
                refuses(json{{"state", "bubble"}, {"version", "65535.0.1"}}, ready) && !fs::exists(home),
            "observer interrupted or downgrade accepted");
    auto hidden = ready;
    hidden["onScreen"] = false;
    require(refuses(closed, hidden) && !fs::exists(menu) && !fs::exists(config),
            "installer published entries before the window was ready");
    const auto first = installFixture(source, home, menu, closed, ready);
    const auto expected = home / CUEFRAME_VERSION / "plugin" / "bin" / "CueFrame.exe";
    auto spec = readJson(config).at("mcpServers").at("cueframe");
    require(first.at("executable") == utf8(expected.native()) && first.at("mcpConfig") == utf8(config.native()) &&
                spec.at("command") == first.at("executable") && spec.at("args") == json::array({"--mcp"}) &&
                fs::is_regular_file(expected) && fs::is_regular_file(menu),
            "standalone installer failed to create durable entries");
    auto savedTime = fs::last_write_time(expected);
    require(installFixture(source, home, menu, ready, ready) == first && fs::last_write_time(expected) == savedTime,
            "repeat installation replaced the application");
    writeFile(config, R"({"mcpServers":{"other":{"command":"other"}}})");
    require(refuses(ready, ready) && readJson(config)["mcpServers"].contains("other"),
            "installer overwrote a foreign agent configuration");
    fs::remove(config);
    const auto ui = expected.parent_path().parent_path() / "ui" / "app.js";
    writeFile(ui, "foreign data");
    require(refuses(closed, ready) && readFile(ui) == "foreign data", "installer modified a conflicting folder");
}
} // namespace cf

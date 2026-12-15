#include "studio.h"
#include "storage.h"
#include "update.h"
#include "version.h"

namespace cf {
namespace {
constexpr int64_t day = 86400;
constexpr auto interrupted = "请先完成当前操作，再点击更新";
} // namespace

void Studio::initUpdates() {
    if (!update.loaded) {
        update.loaded = true;
        try {
            updates::activate(executable(), CUEFRAME_VERSION);
            auto saved = readJson(data() / L"updates.json");
            update.automatic = saved.value("automatic", true);
            if (saved.value("current", "") == CUEFRAME_VERSION) {
                update.nextCheck = min<int64_t>(saved.value("next", int64_t{}), unixSeconds() + day);
                auto offer = saved.value("available", "");
                if (updates::versionNumber(offer) > updates::versionNumber(CUEFRAME_VERSION)) {
                    update.available = offer;
                    update.phase = "available";
                }
            }
        } catch (const std::exception&) {
            update.error = "无法读取或保存更新状态";
            update.phase = "failed";
        }
#ifndef CUEFRAME_CHECKS
        SetTimer(hwnd, updateTimer, 5000, nullptr);
#endif
    }
    notifyUpdate();
}
void Studio::saveUpdatePolicy() {
    try {
        writeFile(data() / L"updates.json", json{{"automatic", update.automatic},
                                                 {"next", update.nextCheck},
                                                 {"available", update.available},
                                                 {"current", CUEFRAME_VERSION}}
                                                .dump());
    } catch (const std::exception&) {
        update.error = "无法保存更新设置";
    }
}
void Studio::notifyUpdate() {
    send({{"event", "update"},
          {"phase", update.phase},
          {"available", update.available},
          {"automatic", update.automatic},
          {"progress", update.progress},
          {"error", update.error}});
}
void Studio::pollUpdates() {
    if (!update.automatic || update.working() || !webReady || !canSwitch() || unixSeconds() < update.nextCheck)
        return;
    requestUpdate(false);
}
bool Studio::safeToRestart() const {
    return webReady && canSwitch() && !observer && !result && (ticket.empty() || draftDone);
}
void Studio::updateError(const string& reason) {
    update.phase = "failed";
    update.error = reason;
    notifyUpdate();
    if (compact && !overlay && !closing && !update.available.empty()) {
        RECT strip{};
        if (GetWindowRect(hwnd, &strip)) {
            bubbleTip.attach(hwnd);
            bubbleTip.show(wide(reason), strip, strip.left + width(strip) / 2);
            SetTimer(hwnd, updateHintTimer, 3500, nullptr);
        }
    }
}
void Studio::requestUpdate(bool install) {
    if (closing || update.working() || (install && update.available.empty()))
        return;
    if (install && !safeToRestart()) {
        updateError(!ticket.empty() && !draftDone ? "请先关闭对话中的 CueFrame 面板" : interrupted);
        return;
    }
    update.error.clear();
    update.progress = 0;
    update.phase = install ? "fetching" : "checking";
    notifyUpdate();
    try {
        updateWorker = std::jthread([this, install, expected = update.available](std::stop_token stop) {
            json result{{"event", "updateTask"}};
            try {
                // Re-check on click. A withdrawn or superseded offer must not be installed.
                auto latest = updates::latest(stop);
                if (install && latest.version == expected) {
                    auto zip = updates::package(latest, stop, [this](int percent) {
                        post({{"event", "updateTask"}, {"progress", percent}});
                    });
                    if (stop.stop_requested())
                        return;
                    auto file = updates::stage(latest, zip, CUEFRAME_VERSION);
                    result["staged"] = utf8(file.native());
                } else {
                    result["latest"] = latest.version;
                }
            } catch (const fs::filesystem_error&) {
                result["error"] = "无法保存更新包，请检查权限和磁盘空间";
            } catch (const std::runtime_error& e) {
                result["error"] = e.what();
            } catch (const std::exception&) {
                result["error"] = "更新失败，请重试";
            }
            if (!stop.stop_requested())
                post(std::move(result));
        });
    } catch (const std::exception&) {
        updateError("无法启动更新，请稍后重试");
    }
}
void Studio::receiveUpdate(const json& event) {
    if (!update.working())
        return;
    if (event.contains("progress")) {
        update.progress = event.at("progress").get<int>();
        notifyUpdate();
        return;
    }
    const bool install = update.phase == "fetching";
    if (event.contains("error")) {
        if (!install) {
            update.nextCheck = unixSeconds() + 3600;
            saveUpdatePolicy();
        }
        updateError(event.at("error").get<string>());
        return;
    }
    if (event.contains("latest")) {
        auto version = event.at("latest").get<string>();
        update.available = updates::versionNumber(version) > updates::versionNumber(CUEFRAME_VERSION) ? version : "";
        update.phase = update.available.empty() ? "current" : "available";
        update.nextCheck = unixSeconds() + day;
        saveUpdatePolicy();
        notifyUpdate();
        return;
    }
    // A hotkey, an audio test or a newly attached panel may have arrived
    // during the download. A busy studio requires another explicit click.
    if (!safeToRestart()) {
        updateError(interrupted);
        return;
    }
    try {
        // Keep the old UI alive until the child has initialized its runtime,
        // acquired the normal instance gate and requested a matching handoff.
        updateProcess = updates::start(wide(event.at("staged").get<string>()), compact);
        updateDeadline = GetTickCount64() + 15000;
    } catch (const std::exception&) {
        updateError("新版无法启动，已保留当前版本");
    }
}
void Studio::checkUpdateProcess() {
    if (!updateProcess || closing)
        return;
    if (WaitForSingleObject(updateProcess, 0) == WAIT_TIMEOUT && GetTickCount64() < updateDeadline)
        return;
    CloseHandle(std::exchange(updateProcess, nullptr));
    updateError(safeToRestart() ? "新版未能启动，点击重试" : interrupted);
}
} // namespace cf

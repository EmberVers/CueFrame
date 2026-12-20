#pragma once
#include "board_process.h"
#include "board_links.h"
#include "../src/board_media.h"
#include "../src/board_store.h"
#include "../src/board_tools.h"

namespace cf {
void setTestRoot(const fs::path&);
}

namespace cf::board {
// --board-tools offline never contacts a server. video and links each exercise only that pinned upstream release.
inline int checkTools() {
    int count{};
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    const auto mode = args && count == 3 ? utf8(args[2]) : "";
    const auto kind = mode == "public" || mode == "recognize" ? "links" : mode;
    LocalFree(args);
    if (kind != "offline" && kind != "video" && kind != "links")
        return 3;
    const auto dir = executable().parent_path() / "check";
    const auto result = dir / ("board-tools-" + mode + ".json");
    const auto sandbox = dir / token();
    json report{{"kind", kind}};
    auto require = [](bool ok, const char* reason) {
        if (!ok)
            throw std::runtime_error(reason);
    };
    try {
        setTestRoot(sandbox / L"测试 tools");
        const auto root = data() / "Tools";
        std::stop_source cancelled;
        cancelled.request_stop();
        try {
            prepareTools("links", cancelled.get_token(), {});
            throw std::logic_error("pre-cancelled preparation was accepted");
        } catch (const std::runtime_error&) {
            require(!fs::exists(root), "cancelled preparation created a tool directory");
        }
        auto rejects = [&](const string& key, bool cancel) {
            std::stop_source abort;
            bool started = false;
            try {
                prepareTools(key, abort.get_token(), [&](int percent) {
                    started = true;
                    require(percent == 0, "unexpected download");
                    abort.request_stop();
                });
            } catch (const std::exception&) {
                return started == cancel;
            }
            return false;
        };
        require(rejects("../video", false) && rejects("all", false), "arbitrary component accepted");
        require(rejects("video", true) && rejects("links", true) && fs::is_empty(root),
                "cancelled preparation left files");
        const auto conflict = root / "video" / "ffmpeg.exe";
        writeFile(conflict, "user");
        require(!verifiedTool(conflict) && tool("ffmpeg") != conflict, "unverified managed tool accepted");
        require(rejects("video", false) && readFile(conflict) == "user", "existing tool was replaced");
        fs::remove(conflict);
        fs::remove(root / "video");
        report["protected"] = true;
        if (kind != "offline") {
            if (mode == "recognize") {
                // Only reuse a pinned QA binary. prepareTools verifies the
                // copy and both licenses before the test runs anything.
                const auto cache = dir.parent_path().parent_path() / "link-qa" / "links";
                if (verifiedTool(cache / "yt-dlp.exe")) {
                    fs::create_directory(root / kind);
                    for (auto file : {"yt-dlp.exe", "LICENSE", "THIRD_PARTY_LICENSES.txt"})
                        fs::copy_file(cache / file, root / kind / file);
                    report["cached"] = true;
                }
            }
            int last = -1;
            prepareTools(kind, {}, [&](int percent) {
                require(percent >= last && percent <= 100, "invalid progress");
                last = percent;
            });
            require(last == 100, "missing completion");
            const auto installed = root / kind;
            const bool video = kind == "video";
            require(!fs::exists(root / (video ? "links" : "video")), "installed unselected tools");
            if (video)
                require(tool("ffmpeg") == installed / "ffmpeg.exe" && tool("ffprobe") == installed / "ffprobe.exe",
                        "FFmpeg not available");
            else
                require(tool("yt-dlp") == installed / "yt-dlp.exe" &&
                            fs::is_regular_file(installed / "THIRD_PARTY_LICENSES.txt"),
                        "yt-dlp or its license missing");
            int calls = 0;
            prepareTools(kind, {}, [&](int percent) {
                require(percent == 100, "repeat preparation downloaded again");
                ++calls;
            });
            require(calls == 1, "repeat preparation failed");
            report["installed"] = true;
            // Opt-in fixture only. Use the public sample from MDN's video element example.
            const string url = "https://developer.mozilla.org/shared-assets/videos/flower.mp4";
            if (mode == "recognize") {
                auto recognized = recognizeLink(url, {});
                require(!recognized.at("title").get<string>().empty(), "active recognition missing video");
                report["recognized"] = true;
                try {
                    recognizeLink("https://developer.mozilla.org/shared-assets/videos/cueframe-missing-sample.mp4", {});
                    throw std::logic_error("a missing MP4 was recognized");
                } catch (const std::runtime_error& e) {
                    require(string(e.what()).find("失效") != string::npos, "expected a missing video error");
                    report["expiredRejected"] = true;
                }
            } else if (mode == "public") {
                auto card = probeLink(url, {});
                require(card["title"] == "flower.mp4", "unexpected direct video");
                Scratch work;
                int events = 0;
                const auto downloaded = downloadLink(url, 0, work.path, {}, [&](const json& progress) {
                    ++events;
                    report["progress"] = progress;
                });
                require(events >= 2 && fs::file_size(downloaded) > 1000, "no video or progress");
                auto info = mediaInfo(downloaded, {});
                report["frames"] = info.at("frames");
                report["width"] = info.at("width");
                require(info.at("frames") > 1 && info.at("width") > 0, "download not playable");
            }
        }
    } catch (const std::exception& e) {
        report["error"] = e.what();
    }
    std::error_code ec;
    fs::remove_all(sandbox, ec);
    if (ec)
        report["cleanup"] = false;
    writeFile(result, report.dump());
    return ec || report.contains("error") ? 1 : 0;
}
} // namespace cf::board

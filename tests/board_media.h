#pragma once
#include "../src/board_media.h"

namespace cf::board {
// JSON request/reply files allow the Python driver to verify the exact C++ host entry points.
inline int checkMedia() {
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args || count != 4) {
        LocalFree(args);
        return 2;
    }
    fs::path request(args[2]), response(args[3]);
    LocalFree(args);
    json reply;
    try {
        auto job = json::parse(readFile(request));
        const fs::path file(wide(job.at("source").get<string>()));
        std::stop_source stop;
        if (job.value("cancel", false))
            stop.request_stop();
        if (job.contains("mode")) {
            renderMedia(file, fs::path(wide(job.at("dest").get<string>())), job.at("mode").get<string>(),
                        job.at("first"), job.at("last"), job.at("info"), stop.get_token());
            reply = {{"ok", true}};
        } else
            reply = mediaInfo(file, stop.get_token());
    } catch (const std::exception& e) {
        reply = {{"error", e.what()}};
    }
    writeFile(response, reply.dump());
    return reply.contains("error") ? 1 : 0;
}
} // namespace cf::board

#pragma once
#include "../src/board_store.h"
#include <shellapi.h>

namespace cf {
void setTestRoot(const fs::path&);
}

namespace cf::board {
// All paths are fixed names inside an isolated token. No user path is accepted on the command line.
inline int checkStorage() {
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    auto id = args && count == 3 ? utf8(args[2]) : "";
    LocalFree(args);
    if (!validToken(id))
        return 3;
    const auto dir = executable().parent_path() / L"check/board-storage" / id;
    const auto file = dir / L"画板 副本.frameref";
    json result;
    try {
        setTestRoot(dir / L"profile");
        auto job = json::parse(readFile(dir / L"job.json", maxDocument + 4096));
        const auto action = job.at("action").get<string>();
        std::stop_source cancel;
        if (job.value("cancel", false))
            cancel.request_stop();
        if (action == "ingest") {
            const auto input = dir / L"镜头 甲.GIF";
            const auto first = ingest(input);
            const auto other = ingest(dir / L"副本 一.gif");
            const auto bytes = ingestData(readFile(input), ".gif");
            if (other != first || bytes != first || readFile(source(first)) != readFile(input))
                throw std::runtime_error("media snapshot mismatch");
            result = asset(first, utf8(input.filename().native()));
        } else if (action == "save") {
            pack(file, job.at("doc"), cancel.get_token(), [&](int) {
                if (job.value("during", false))
                    cancel.request_stop();
            });
            result = true;
        } else if (action == "open") {
            result = load(file, cancel.get_token());
        } else if (action == "remember") {
            remember(job.at("doc"), file, job.at("dirty").get<bool>());
            result = true;
        } else if (action == "restore") {
            result = restore();
        } else
            return 3;
    } catch (const std::exception& e) {
        result = {{"error", e.what()}};
    }
    auto body = result.dump(-1, ' ', true, json::error_handler_t::replace);
    DWORD bytes{};
    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), body.data(), DWORD(body.size()), &bytes, nullptr) ||
        bytes != body.size())
        return 3;
    return result.contains("error") ? 1 : 0;
}
} // namespace cf::board

#pragma once
#include "../src/board_pur.h"
#include <shellapi.h>

namespace cf::board {
inline int checkPur() {
    int count{};
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    auto id = args && count == 3 ? utf8(args[2]) : "";
    if (args)
        LocalFree(args);
    if (!validToken(id))
        return 3;
    auto file = executable().parent_path() / L"check/board-pur" / id / L"input.pur";
    json report{{"items", json::array()}};
    try {
        report["skipped"] = importPur(file, [&](PurItem&& item) {
            report["items"].push_back({{"name", item.name},
                                       {"text", item.text},
                                       {"type", item.extension},
                                       {"size", item.bytes.size()},
                                       {"x", item.x},
                                       {"y", item.y},
                                       {"w", item.w},
                                       {"h", item.h},
                                       {"angle", item.angle},
                                       {"flipX", item.flipX},
                                       {"flipY", item.flipY},
                                       {"speed", item.speed}});
        });
    } catch (const std::exception& e) {
        report["error"] = e.what();
    }
    const auto body = report.dump(-1, ' ', true, json::error_handler_t::replace);
    DWORD bytes{};
    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), body.data(), DWORD(body.size()), &bytes, nullptr) ||
        bytes != body.size())
        return 3;
    return report.contains("error") ? 1 : 0;
}
} // namespace cf::board

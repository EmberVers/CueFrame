#pragma once
#include "common.h"

namespace cf::board {
fs::path tool(const string& name);
struct ProcessResult {
    int code{};
    string out, err;
};
// No shell. Passing onLine streams stdout instead of retaining it.
ProcessResult runTool(const fs::path& exe, const vector<wstring>& args, std::stop_token stop,
                      size_t limit = 16 * 1024 * 1024, unsigned timeoutSec = 600,
                      const std::function<void(const string&)>& onLine = {});
} // namespace cf::board

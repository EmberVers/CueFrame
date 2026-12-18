#pragma once
#include "common.h"
#include <stop_token>

namespace cf::board {
bool verifiedTool(const fs::path& path);
// Only called after the user explicitly selects "video" or "links".
void prepareTools(const string& kind, std::stop_token stop, const std::function<void(int)>& progress);
} // namespace cf::board

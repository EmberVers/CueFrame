#pragma once
#include "common.h"
#include <stop_token>

namespace cf::board {
bool verifiedTool(const fs::path& path);
// Prepare an explicitly requested media component, including video-link recognition.
void prepareTools(const string& kind, std::stop_token stop, const std::function<void(int)>& progress);
} // namespace cf::board

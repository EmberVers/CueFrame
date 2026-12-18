#pragma once
#include "common.h"
#include <stop_token>

namespace cf::board {
// Times are frame starts relative to the first displayed frame. The final boundary is duration.
json mediaInfo(const fs::path& file, std::stop_token stop);
// first and last are one-based and inclusive. A proxy always covers the entire source.
void renderMedia(const fs::path& file, const fs::path& out, const string& mode, int first, int last, const json& info,
                 std::stop_token stop);
} // namespace cf::board

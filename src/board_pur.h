#pragma once
#include "common.h"

namespace cf::board {
// Board-space unrotated bounds. Rotation is clockwise about the center.
struct PurItem {
    string name, text, extension;
    string bytes;
    double x{}, y{}, w{}, h{}, angle{};
    bool flipX{}, flipY{};
    double speed = 1;
};

// Reads embedded media and plain text only. Returns unsupported item count.
int importPur(const fs::path& path, const std::function<void(PurItem&&)>& accept);
} // namespace cf::board

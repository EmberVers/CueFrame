#pragma once
#include "common.h"
#include <stop_token>

namespace cf::board {
// Syntax check only. Network destinations are checked again at connection time.
bool publicLink(const string& url);
json probeLink(const string& url, std::stop_token stop);
// Explicit recognition checks the remote resource even for a direct .mp4 URL.
json recognizeLink(const string& url, std::stop_token stop);
// An empty heights array means the source offers only its original file (height 0).
fs::path downloadLink(const string& url, int height, const fs::path& workDir, std::stop_token stop,
                      const std::function<void(const json&)>& update);
} // namespace cf::board

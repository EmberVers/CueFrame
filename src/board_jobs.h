#pragma once
#include "common.h"

namespace cf::board {
// Native file choices are kept out of the renderer request. All long
// running operations run off the window thread and accept cancellation.
struct Request {
    json args;
    vector<fs::path> files;
    fs::path dest;
};
json execute(const Request& job, std::stop_token stop, const std::function<void(const json&)>& progress);
json capabilities();
} // namespace cf::board

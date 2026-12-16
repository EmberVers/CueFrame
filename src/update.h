#pragma once
#include "common.h"

namespace cf::updates {
struct Release {
    string version;
    string hash;
    size_t bytes{};
    bool operator==(const Release&) const = default;
};
struct Development {
    bool enabled = false;
    Release candidate;
    bool preferred(std::string_view stable, std::string_view current) const;
};
Development development();
string localPackage(const Release& expected);
using Progress = std::function<void(int)>;

uint64_t versionNumber(std::string_view text);
Release parseRelease(const json& doc);
Release parseChecksum(const string& version, std::string_view body);
Release latest(std::stop_token stop = {});
json checkLatest();
string sha256(std::string_view bytes);
fs::path stage(const Release& release, const string& zip, std::string_view current);
string package(Release& release, std::stop_token stop, const Progress& progress);
HANDLE start(const fs::path& binary, bool asBubble);
void activate(const fs::path& binary, std::string_view version);
fs::path installed(std::string_view current);
std::optional<int> forward(const wstring& mode);
#ifdef CUEFRAME_CHECKS
int checkRelay(bool mcp);
#endif
} // namespace cf::updates

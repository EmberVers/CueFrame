#pragma once
#include "common.h"

namespace cf::board {
constexpr size_t maxItems = 4096;
constexpr size_t maxDocument = 8 * 1024 * 1024;
fs::path home();
fs::path media();
fs::path exports();
string extension(const fs::path& path);
bool isSource(const string& key);
string mediaType(const string& extension);
fs::path source(const string& key);
string ingest(const fs::path& file, std::stop_token stop = {});
string ingestData(std::string_view bytes, const string& suffix);
json asset(const string& key, string name);
json blank();
json load(const fs::path& file, std::stop_token stop = {});
void pack(const fs::path& dest, const json& doc, std::stop_token stop = {},
          const std::function<void(int)>& progress = {});
void validate(const json& doc);
void remember(const json& doc, const fs::path& original, bool dirty);
json restore();
void cleanup();
struct Scratch {
    const fs::path path;
    Scratch();
    ~Scratch();
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
};
} // namespace cf::board

#pragma once
#include "common.h"
namespace cf {
json managementTools();
json clipInfo(const fs::path& path);
json desktopHistory();
json cleanUnpinned(const string& previewToken);
json manage(const string& name, const json& args);
int cli(const vector<string>& args);
} // namespace cf

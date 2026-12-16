#pragma once
#include "storage.h"
namespace cf {
int serve();
json openLauncher(bool asBubble, const fs::path& installed = {});
fs::path receipt(const string& id);
void publishSelection(const string& id, const fs::path& file);
void closePanel(const string& id);
} // namespace cf

#pragma once
#include "common.h"
namespace cf {
json managementTools();
json manage(const string& name, const json& args);
int cli(const vector<string>& args);
} // namespace cf

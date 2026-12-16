#pragma once
#include "common.h"

namespace cf {
json mcpConfig(const fs::path& binary);
json installDesktop();
#ifdef CUEFRAME_CHECKS
json installFixture(const fs::path& source, const fs::path& home, const fs::path& shortcut, const json& before,
                    const json& after);
#endif
} // namespace cf

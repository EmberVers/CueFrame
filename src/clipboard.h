#pragma once
#include "common.h"

namespace cf {
// The checks use a private data object so tests never change a user's clipboard.
struct MediaClipboard {
    decltype(&OpenClipboard) open = OpenClipboard;
    decltype(&EmptyClipboard) empty = EmptyClipboard;
    decltype(&SetClipboardData) set = SetClipboardData;
    decltype(&CloseClipboard) close = CloseClipboard;
    void copy(HWND owner, const fs::path& file) const;
    void publishFiles(HWND owner, const vector<fs::path>& files, const fs::path& png = {}) const;
};
} // namespace cf

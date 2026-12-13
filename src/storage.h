#pragma once
#include "common.h"
namespace cf {
enum class Life { draft, expiring, pinned, unmanaged };
struct Retention {
    Life life = Life::unmanaged;
    int64_t expires = 0;
    string revision;
};
bool isClip(const fs::path& file);
bool isDraft(const fs::path& file);
fs::path drafts();
int retentionDays();
void retentionDays(int n);
Retention lookup(const fs::path& file);
fs::path keep(const fs::path& file, bool pinned);
void discard(const fs::path& file);
enum class SavedAction { pin, unpin, erase };
void editSaved(const fs::path& file, const string& revision, SavedAction action);
int cleanExpired();
int64_t unixSeconds();
} // namespace cf

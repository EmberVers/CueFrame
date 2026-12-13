#pragma once
#include "keys.h"
#include "storage.h"
namespace cf {
inline void require(bool ok, const char* problem) {
    if (!ok)
        throw std::runtime_error(problem);
}
inline void testState(json& doc) {
    retentionDays(7);
    auto newDraft = []() {
        auto p = clipName(false);
        writeFile(p, "trial");
        return p;
    };
    auto makeOld = [](const fs::path& file) {
        auto record = data() / L"Retention" / (file.filename().wstring() + L".json");
        auto j = readJson(record);
        j["expires"] = unixSeconds() - 1;
        writeFile(record, j.dump());
    };
    auto pending = newDraft();
    require(isDraft(pending) && !isClip(pending), "draft entered history");
    discard(pending);
    require(!fs::exists(pending), "discard failed");
    auto saved = keep(newDraft(), false);
    auto ttl = lookup(saved).expires - unixSeconds();
    require(isClip(saved) && abs(ttl - 7 * 86400LL) < 2, "timer wrong");
    auto pinned = keep(newDraft(), true);
    auto changed = keep(newDraft(), false);
    auto legacy = clips() / newDraft().filename();
    writeFile(legacy, "unmanaged");
    makeOld(saved);
    makeOld(changed);
    writeFile(changed, "replacement");
    require(cleanExpired() == 1 && !fs::exists(saved), "expired clip retained");
    require(readFile(changed) == "replacement" && fs::exists(pinned) && fs::exists(legacy),
            "untracked or pinned file removed");
    require(lookup(pinned).life == Life::pinned, "pin missing");
    keep(pinned, false);
    require(lookup(pinned).life == Life::expiring, "unpin failed");
    makeOld(pinned);
    keep(pinned, true);
    require(cleanExpired() == 0 && fs::exists(pinned), "repinned clip removed");
    bool blocked = false;
    try {
        discard(legacy);
    } catch (...) {
        blocked = true;
    }
    require(blocked && fs::exists(legacy), "unexpected deletion of legacy");
    doc["storage"] = "discard, TTL, pin, unpin, repin, legacy and replaced-file protection passed";
    auto stale = lookup(legacy);
    require(stale.life == Life::unmanaged && !stale.revision.empty(), "legacy item lost its identity");
    editSaved(legacy, stale.revision, SavedAction::unpin);
    require(lookup(legacy).life == Life::expiring && lookup(legacy).expires > unixSeconds() + 6 * 86400,
            "explicit unpin did not adopt an older clip");
    editSaved(legacy, lookup(legacy).revision, SavedAction::pin);
    require(lookup(legacy).life == Life::pinned, "list pin failed");
    auto rejected = [](const fs::path& p, const string& rev, SavedAction op) {
        try {
            editSaved(p, rev, op);
        } catch (...) {
            return true;
        }
        return false;
    };
    require(rejected(legacy, stale.revision, SavedAction::erase) && fs::exists(legacy),
            "stale history selection removed a pinned file");
    auto key = lookup(changed).revision;
    writeFile(changed, "second replacement");
    require(rejected(changed, key, SavedAction::erase) && rejected(changed, key, SavedAction::unpin) &&
                readFile(changed) == "second replacement",
            "history action affected a different file with the same name");
    auto temp = newDraft();
    require(rejected(temp, key, SavedAction::erase) && fs::exists(temp), "history action affected a draft");
    discard(temp);
    editSaved(legacy, lookup(legacy).revision, SavedAction::erase);
    require(!fs::exists(legacy) && !fs::exists(data() / L"Retention" / (legacy.filename().wstring() + L".json")) &&
                fs::exists(pinned),
            "explicit delete did not remove exactly the chosen clip and its index entry");
    doc["history"] = "manual legacy unpin, repin, delete, stale, replaced and draft safeguards passed";
    require(!Binding{MOD_CONTROL, 'V'}.valid() && !Binding{MOD_CONTROL, 'Z'}.valid() &&
                !Binding{MOD_ALT, VK_F4}.valid() && Binding{MOD_CONTROL | MOD_ALT, 'V'}.valid(),
            "editing shortcuts are not protected");
    doc["preservedEditing"] = true;
    Bindings hot{};
    HWND h = CreateWindowExW(0, L"STATIC", L"Keys", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr),
                             nullptr);
    Binding k{MOD_CONTROL | MOD_SHIFT, VK_F18};
    updateBinding(h, hot, 0, k);
    require(getBindings() == hot, "shortcuts not persisted");
    blocked = false;
    try {
        updateBinding(h, hot, 1, k);
    } catch (...) {
        blocked = true;
    }
    require(blocked && hot[1].vk == 0, "duplicate assigned");
    Binding other{MOD_CONTROL | MOD_SHIFT, VK_F19};
    require(other.bind(h, 20), "test combo occupied");
    blocked = false;
    try {
        updateBinding(h, hot, 0, other);
    } catch (...) {
        blocked = true;
    }
    require(blocked && hot[0] == k, "hotkey collision ignored");
    UnregisterHotKey(h, 20);
    updateBinding(h, hot, 0, {});
    require(getBindings() == hot, "clear failed");
    DestroyWindow(h);
    doc["keys"] = "persist, duplicate, Win32 collision, clear passed";
}
} // namespace cf

#include <condition_variable>
namespace cf {
struct QuietSine final : Sound {
    void read(Tick at, std::span<float> output) override {
        double phase = double(at % second) / second;
        for (size_t i = 0; i < output.size(); ++i)
            output[i] = .017f * float(std::sin(2 * 3.1415926535 * 410 * (phase + double(i) / rate)));
    }
};
inline void checkAudition(json& summary) {
    Audition a;
    Settings cfg;
    cfg.gain = 5;
    cfg.enhance = false;
    std::mutex lock;
    std::condition_variable cv;
    json result;
    bool pending = false;
    auto post = [&](json msg) {
        if (msg.at("event") == "level")
            return;
        std::lock_guard hold(lock);
        result = std::move(msg);
        pending = true;
        cv.notify_one();
    };
    auto wait = [&]() {
        std::unique_lock hold(lock);
        require(cv.wait_for(hold, std::chrono::seconds(2), [&]() { return pending; }), "sample timed out");
        pending = false;
        require(result.value("event", "") == "audition", "no audio");
        return result;
    };
    for (int ms : {1000, 240, 5250}) {
        a.start(cfg, post, std::make_unique<QuietSine>());
        Sleep(ms);
        a.finish();
        auto s = wait();
        double d = s.at("duration");
        require(std::abs(d - ms / 1000.) < .11, "audition duration mismatch");
        require(s.at("raw").get<string>().size() > ms * 100 && s.at("out") != s.at("raw"), "missing WAV");
        Settings alt = cfg;
        alt.gain = 15;
        a.adjust(alt, post);
        auto adjusted = wait();
        require(s.at("raw") == adjusted.at("raw") && s.at("out") != adjusted.at("out"), "reprocessing mismatch");
        summary["clips"].push_back({{"requestedMs", ms},
                                    {"duration", d},
                                    {"raw", s.at("max")},
                                    {"output", s.at("peak")},
                                    {"adjusted", adjusted.at("peak")}});
    }
    a.start(cfg, post, std::make_unique<QuietSine>());
    Sleep(100);
    a.stop();
    require(!pending, "cancel must clear the audition");
    summary["cancelled"] = true;
}
} // namespace cf

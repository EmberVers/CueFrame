#pragma once
#include "update.h"
#include "version.h"
#include "fixtures.h"

namespace cf {
void setTestRoot(const fs::path&);
// Only synthetic fixtures and the public release can enter this test store.
// The public download is only inspected. The relay test checks a local build hash.
inline int checkUpdatePackage(const fs::path& dir, bool online) {
    using namespace updates;
    json doc;
    const auto box = dir / L"update-checks";
    try {
        auto sandbox = box / token();
        setTestRoot(sandbox);
        require(sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                "SHA-256 test vector failed");
        require(versionNumber("0.10.0") > versionNumber("0.9.99") &&
                    versionNumber("1.0.0") > versionNumber("0.65535.65535"),
                "non-numeric comparison");
        for (const auto v :
             {"", "0.0.0", "v1.2.3", "1.0.1-beta", "1.2", "1.2.3.0", "1.2.65536", "1.02.3", "../1.0.0"})
            require(!versionNumber(v), "invalid version accepted");
        auto rejects = [](auto fn) {
            try {
                fn();
            } catch (const std::exception&) {
                return true;
            }
            return false;
        };
        string zip;
        Release r;
        if (online) {
            r = latest();
            int last = -1;
            zip = package(r, {}, [&](int pct) {
                require(pct > last && pct <= 100, "invalid progress");
                last = pct;
            });
            require(zip.size() == r.bytes && sha256(zip) == r.hash && last == 100, "public download mismatch");
            doc["download"] = r.version;
            doc["sha256"] = r.hash;
        } else {
            auto feed = readJson(box / "release.json");
            r = parseRelease(feed);
            const auto line = r.hash + "  CueFrame-" + r.version + "-win-x64.zip";
            require(parseChecksum(r.version, line + "\r\n").hash == r.hash &&
                        parseChecksum(r.version, line + "\n").hash == r.hash,
                    "invalid checksum format");
            for (const auto& text : {line + " extra", line + "\n" + line, "X" + line.substr(1), line.substr(1)})
                require(rejects([&] { parseChecksum(r.version, text); }), "ambiguous checksum accepted");
            require(rejects([&] { parseChecksum("99.999.1", line); }), "checksum for different version accepted");
            for (string key : {"draft", "prerelease"}) {
                auto bad = feed;
                bad[key] = true;
                require(rejects([&] { parseRelease(bad); }), "unstable release accepted");
            }
            for (string key : {"name", "state", "browser_download_url", "digest", "size"}) {
                auto bad = feed;
                bad["assets"][0][key] = "invalid";
                require(rejects([&] { parseRelease(bad); }), "untrusted asset accepted");
            }
            auto duplicate = feed;
            duplicate["assets"].push_back(feed["assets"][0]);
            require(rejects([&] { parseRelease(duplicate); }), "ambiguous assets");
            zip = readFile(box / "good.zip", 16 * 1024 * 1024);
            require(r.version == CUEFRAME_VERSION && !zip.empty(), "incorrect local fixture version");
        }
        if (r.version == CUEFRAME_VERSION) {
            constexpr auto old = "0.1.0";
            require(rejects([&] { stage(r, zip, r.version); }) && rejects([&] { stage(r, zip, "65535.0.1"); }),
                    "downgrade accepted");
            auto damaged = zip;
            damaged[0] ^= 1;
            require(rejects([&] { stage(r, damaged, old); }), "corrupt archive accepted");
            if (!online) {
                for (const auto name :
                     {"traversal.zip", "duplicate.zip", "mismatch.zip", "missing.zip", "broken.zip"}) {
                    auto bad = readFile(box / name, 16 * 1024 * 1024);
                    require(!bad.empty() && rejects([&] { stage({r.version, sha256(bad), bad.size()}, bad, old); }),
                            "invalid ZIP or plugin manifest accepted");
                }
            }
            auto binary = stage(r, zip, old);
            require(fs::is_regular_file(binary) && installed(old).empty(), "staging switched the active version");
            require(rejects([&] { activate(binary, "9.9.9"); }), "wrong activation accepted");
            activate(fs::canonical(binary), r.version);
            require(installed(old) == binary && installed(r.version).empty(),
                    "cold start or same-version guard failed");
            auto folder = binary.parent_path().parent_path();
            auto ui = readFile(folder / "ui/app.js");
            writeFile(folder / "ui/app.js", "bad");
            require(installed(old).empty(), "damaged update was preferred to local fallback");
            require(!fs::exists(sandbox / "escaped.txt"), "ZIP escaped test folder");
            writeFile(folder / "ui/app.js", ui);
            require(installed(old) == binary, "valid installation did not recover");
            doc["sandbox"] = utf8(sandbox.filename().native());
            doc["validated"] = true;
        }
    } catch (const std::exception& e) {
        doc["error"] = e.what();
    }
    writeFile(dir / (online ? "update-online.json" : "update-test.json"), doc.dump(2));
    return doc.contains("error") ? 1 : 0;
}
} // namespace cf

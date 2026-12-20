// Offline link-card tests. Replace only the process boundary. The link policy,
// format selection, descriptors, progress and cleanup are the production code.
#include "board_links.h"
#include "board_process.h"
#include <iostream>
#include <source_location>

namespace cf::board {
namespace {
void require(bool ok, std::source_location where = std::source_location::current()) {
    if (!ok)
        throw std::logic_error("link check failed on line " + std::to_string(where.line()));
}
template <class F> void rejects(F fn) {
    try {
        fn();
    } catch (const std::runtime_error&) {
        return;
    }
    require(false);
}
const string page = "https://www.example.com/watch?id=2";
const string direct = "https://cdn.example.com/source.MP4?share=1";
const string video = "https://cdn.example.com/hd.mp4";
const string audio = "https://cdn.example.com/track.m4a";
json fixture;
string extractorError;
int probes = 0, transfers = 0, merges = 0;
bool missing = false, broken = false, login = false;
const string mediaHeader("\0\0\0\x10"
                         "ftypisom\0\0\0\0",
                         16);
} // namespace

fs::path tool(const string& name) {
    require(name == "yt-dlp" || name == "ffmpeg");
    return missing ? fs::path{} : fs::path(name);
}
ProcessResult runTool(const fs::path& exe, const vector<wstring>& args, std::stop_token stop, size_t, unsigned,
                      const std::function<void(const string&)>& onLine) {
    if (stop.stop_requested())
        throw std::runtime_error("已取消");
    auto has = [&](const wchar_t* flag) { return std::find(args.begin(), args.end(), flag) != args.end(); };
    auto param = [&](const wchar_t* flag) {
        auto at = std::find(args.begin(), args.end(), flag);
        require(at != args.end() && ++at != args.end());
        return *at;
    };
    if (exe == "ffmpeg") {
        require(param(L"-protocol_whitelist") == L"file" && has(L"-format_whitelist") &&
                std::count(args.begin(), args.end(), L"-i") == 2 && param(L"-c") == L"copy");
        require(fs::path(args.back()).filename() == "merged.mp4");
        ++merges;
        writeFile(args.back(), mediaHeader + "merged");
        return {};
    }
    require(exe == "yt-dlp" && has(L"--ignore-config") && has(L"--no-plugin-dirs") && has(L"--no-cookies") &&
            has(L"--no-cookies-from-browser") && has(L"--no-js-runtimes") && has(L"--no-remote-components") &&
            has(L"--no-cache-dir") && param(L"--xff") == L"never" && has(L"--no-playlist") &&
            param(L"--proxy").starts_with(L"socks5h://cf:") &&
            param(L"--proxy").find(L"@127.0.0.1:") != wstring::npos);
    if (has(L"--simulate")) {
        require(has(L"--dump-single-json") && !has(L"--output") && !onLine &&
                (param(L"--") == wide(page) || param(L"--") == wide(direct)));
        ++probes;
        if (!extractorError.empty())
            return {1, {}, extractorError};
        return {0, fixture.dump(), {}};
    }
    require(onLine && param(L"--downloader") == L"native" && has(L"--progress") && has(L"--newline"));
    auto meta = readJson(param(L"--load-info-json"));
    require(meta.at("url") == video || meta["url"] == audio || meta["url"] == direct);
    require(!meta.contains("webpage_url") && !meta.contains("cookies") && !meta.contains("requested_formats"));
    require(!meta["http_headers"].contains("Authorization") && !meta["http_headers"].contains("Cookie"));
    if (meta["url"] == video)
        require(meta["http_headers"]["Referer"] == "https://www.example.com/");
    auto file = fs::path(param(L"--paths")) / param(L"--output");
    require(file.filename() == (meta["url"] == audio ? "audio.m4a" : "video.mp4"));
    ++transfers;
    writeFile(file, login ? "<html>sign in</html>" : mediaHeader + "synthetic");
    onLine("[download] Destination: ignored");
    onLine("CF|3|NA|NA|NA");
    onLine("CF|6|9|300|0");
    onLine("CF|bad|100|500|0");
    return {broken ? 1 : 0, {}, {}};
}

void checks() {
    for (auto allowed :
         {"https://www.bilibili.com/video/BV123?p=2", "https://b23.tv/abc", "https://youtube.com/watch?v=abc",
          "https://v.douyin.com/demo/", "http://xhslink.com/a", "https://www.xiaohongshu.com/explore/id",
          "https://cdn.example.com:443/video.mp4", "http://example.com:80/a", "https://[2606:4700:4700::1111]/"})
        require(publicLink(allowed));
    for (auto denied : {"file:///C:/local.mp4",
                        "ftp://example.com/a",
                        "javascript:alert(1)",
                        "http://127.0.0.1/",
                        "http://127.1/",
                        "https://0x7f000001/",
                        "http://0177.0.0.1/",
                        "http://2130706433/",
                        "http://10.0.0.1",
                        "https://192.168.100.3/",
                        "http://172.19.5.7",
                        "http://169.254.169.254/",
                        "http://100.64.0.1/",
                        "http://[::1]/",
                        "https://[::ffff:127.0.0.1]/",
                        "https://[fc00::1]/",
                        "http://[fe80::1]/",
                        "https://localhost/",
                        "https://local.home/",
                        "https://printer.local/",
                        "https://host.lan/",
                        "https://invalid..com",
                        "http://user:pw@example.com/",
                        "https://ex%40ample.com/",
                        "https://example.com:444/",
                        "https://example.com\\@localhost/",
                        "https://example.com?\nlocal",
                        "https://example.com?a=1&access_token=account",
                        "https://example.com/clip?password=p"})
        require(!publicLink(denied));
    require(!publicLink(string("http://example.com/") + '\0' + "abc"));
    std::stop_source stopped;
    stopped.request_stop();
    rejects([&] { probeLink(page, stopped.get_token()); });
    rejects([&] { probeLink("http://localhost/", {}); });
    rejects([&] { recognizeLink(direct, stopped.get_token()); });
    rejects([&] { recognizeLink("http://127.0.0.1/private.mp4", {}); });
    missing = true;
    rejects([&] { probeLink(page, {}); });
    rejects([&] { recognizeLink(direct, {}); });
    missing = false;
    auto info = probeLink(direct, {});
    require(info["title"] == "source.MP4" && info["heights"] == json::array() && !probes && !transfers);
    fixture = {{"title", "演示\n片段"},
               {"availability", "public"},
               {"http_headers",
                {{"Cookie", "forbidden"}, {"Authorization", "forbidden"}, {"Referer", "https://www.example.com/"}}},
               {"formats",
                json::array(
                    {{{"height", 720}, {"ext", "mp4"}, {"url", "https://cdn.example.com/sd.mp4"}},
                     {{"height", 1080}, {"ext", "webm"}, {"url", "https://cdn.example.com/other.webm"}},
                     {{"height", 1080}, {"ext", "mp4"}, {"acodec", "none"}, {"url", video}, {"cookies", "forbidden"}},
                     {{"height", 2160}, {"ext", "mp4"}, {"url", "http://192.168.0.10/d.mp4"}},
                     {{"height", 2160}, {"ext", "mp4"}, {"url", video}, {"has_drm", true}},
                     {{"height", 2160}, {"ext", "mp4"}, {"url", video}, {"protocol", "m3u8_native"}},
                     {{"vcodec", "none"}, {"ext", "m4a"}, {"url", audio}}})}};
    info = probeLink(page, {});
    require(info["title"] == "演示 片段" && info["heights"] == json::array({1080, 720}));
    require(info["merge"] == json::array({1080}));
    require(probes == 1 && !transfers && !merges && info.size() == 3);
    const auto original = fixture;
    require(recognizeLink(page, {}) == info);
    for (int code : {404, 410, 401, 403}) {
        extractorError = "HTTP Error " + std::to_string(code) + " while loading " + direct;
        try {
            recognizeLink(direct, {});
            require(false);
        } catch (const std::runtime_error& e) {
            auto reason = string(e.what());
            require(reason.find("https://") == string::npos && reason.find("share=") == string::npos &&
                    reason.find(code == 404 || code == 410 ? "失效" : "限制") != string::npos);
        }
    }
    extractorError.clear();
    fixture = {{"url", direct}, {"ext", "html"}};
    rejects([&] { recognizeLink(direct, {}); });
    fixture = {{"url", direct}, {"ext", "mp4"}, {"vcodec", "none"}, {"acodec", "aac"}};
    rejects([&] { recognizeLink(direct, {}); });
    fixture = {{"url", direct}, {"ext", "mp4"}, {"title", "Direct video"}};
    auto verified = recognizeLink(direct, {});
    require(verified["title"] == "Direct video" && verified["heights"].empty() && !transfers && !merges);
    fixture = original;
    for (auto restriction : {"private", "premium_only", "subscriber_only", "needs_auth", "unlisted"}) {
        fixture["availability"] = restriction;
        rejects([&] { probeLink(page, {}); });
    }
    for (auto field : {"has_drm", "is_live"}) {
        fixture = original;
        fixture[field] = true;
        rejects([&] { probeLink(page, {}); });
    }
    fixture = original;
    fixture["age_limit"] = 18;
    rejects([&] { probeLink(page, {}); });
    fixture = original;
    auto work = executable().parent_path() / ("links-" + token());
    require(fs::create_directory(work));
    rejects([&] { downloadLink(page, 2160, work, {}, {}); });
    require(!transfers && fs::is_empty(work));
    vector<json> events;
    auto output = downloadLink(page, 1080, work, {}, [&](auto event) { events.push_back(event); });
    require(transfers == 2 && merges == 1 && output == work / "merged.mp4" &&
            readFile(output) == mediaHeader + "merged");
    require(events.size() == 10 && events.front()["phase"] == "video" && events[4]["phase"] == "audio" &&
            events[8]["phase"] == "merge" && events.back()["done"] == mediaHeader.size() + 6);
    require(events[1].size() == 2 && events[1]["done"] == 3);
    require(events[2]["done"] == 6 && events[2]["speed"] == 300 && events[2]["eta"] == 0);
    rejects([&] { downloadLink(direct, 0, work, {}, {}); });
    require(fs::remove(output) && fs::is_empty(work));
    broken = true;
    rejects([&] { downloadLink(direct, 0, work, {}, {}); });
    broken = false;
    require(fs::is_empty(work));
    login = true;
    rejects([&] { downloadLink(direct, 0, work, {}, {}); });
    login = false;
    require(fs::is_empty(work));
    std::stop_source cancel;
    rejects([&] {
        downloadLink(page, 1080, work, cancel.get_token(), [&](auto e) {
            if (e["done"] == 3)
                cancel.request_stop();
        });
    });
    require(fs::is_empty(work) && cancel.stop_requested() && merges == 1);
    output = downloadLink(direct, 0, work, {}, {});
    require(output == work / "video.mp4" && readFile(output) == mediaHeader + "synthetic" && merges == 1);
    fs::remove(output);
    require(fs::remove(work));
}
} // namespace cf::board
int main() {
    try {
        cf::board::checks();
        std::cout << "Public URL policy, active link recognition, opaque metadata, selection, separate tracks, "
                     "progress and cleanup passed\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}

#include "update.h"
#include "version.h"
#include <winhttp.h>
#include <charconv>

namespace cf::updates {
namespace {
constexpr std::string_view releases = "https://github.com/EmberVers/CueFrame/releases/";
constexpr size_t maxZip = 16 * 1024 * 1024;
struct CloseInternet {
    void operator()(HINTERNET h) const { WinHttpCloseHandle(h); }
};
using Internet = std::unique_ptr<void, CloseInternet>;
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("连接 GitHub 失败，请稍后重试");
}
void cancelled(std::stop_token stop, ULONGLONG until) {
    if (stop.stop_requested() || GetTickCount64() > until)
        throw std::runtime_error("更新已取消或超时，请重试");
}
string fetch(wstring host, wstring path, size_t limit, std::stop_token stop, const Progress& progress = {}) {
    Internet agent(WinHttpOpen(L"CueFrame/Windows", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0));
    require(agent && WinHttpSetTimeouts(agent.get(), 4000, 6000, 6000, 10000));
    const auto until = GetTickCount64() + (host == L"api.github.com" ? 20000 : 90000);
    for (int i = 0; i < 2; ++i) {
        cancelled(stop, until);
        Internet conn(WinHttpConnect(agent.get(), host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
        require(bool(conn));
        Internet request(WinHttpOpenRequest(conn.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
        DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        require(request &&
                WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)));
        require(
            WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(request.get(), nullptr));
        DWORD code{}, bytes = sizeof(code);
        require(WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                                    &code, &bytes, nullptr));
        if (code == 403 || code == 429)
            throw std::runtime_error("GitHub 暂时限制了请求，请稍后重试");
        if (code == 404)
            throw std::runtime_error("未找到正式版，请稍后重试");
        // Only the fixed asset path may redirect, once, to the GitHub release CDN.
        if (host == L"github.com" && (code == 302 || code == 307)) {
            wchar_t location[8192]{};
            bytes = sizeof(location);
            require(WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_LOCATION, nullptr, location, &bytes, nullptr));
            std::wstring_view url(location);
            host.clear();
            for (auto cdn : {L"release-assets.githubusercontent.com", L"objects.githubusercontent.com"}) {
                const auto prefix = wstring(L"https://") + cdn + L"/";
                if (url.starts_with(prefix)) {
                    host = cdn;
                    path = url.substr(prefix.size() - 1);
                }
            }
            if (host.empty())
                throw std::runtime_error("更新地址不受信任");
            continue;
        }
        require(code == 200);
        string out;
        std::array<char, 32768> block{};
        int reported = -1;
        for (;;) {
            cancelled(stop, until);
            DWORD got{};
            require(WinHttpReadData(request.get(), block.data(), DWORD(block.size()), &got) != FALSE);
            if (!got)
                return out;
            if (out.size() + got > limit)
                throw std::runtime_error("更新包大小不符");
            out.append(block.data(), got);
            const int percent = int(out.size() * 100 / limit);
            if (progress && percent != reported)
                progress(reported = percent);
        }
    }
    throw std::runtime_error("无法连接下载服务器");
}
string nameOf(const string& version) {
    return "CueFrame-" + version + "-win-x64.zip";
}
string assetPath(const string& version) {
    return "download/v" + version + "/" + nameOf(version);
}
} // namespace
uint64_t versionNumber(std::string_view text) {
    uint64_t number = 0;
    for (int i = 0; i < 3; ++i) {
        auto end = text.find('.');
        if ((i == 2) != (end == std::string_view::npos))
            return 0;
        auto part = text.substr(0, end);
        if (part.empty() || part.size() > 5 || (part.size() > 1 && part.front() == '0'))
            return 0;
        unsigned int n{};
        auto result = std::from_chars(part.data(), part.data() + part.size(), n);
        if (result.ec != std::errc{} || result.ptr != part.data() + part.size() || n > 65535)
            return 0;
        number = (number << 16) | n;
        if (i < 2)
            text.remove_prefix(end + 1);
    }
    return number;
}
Release parseRelease(const json& doc) {
    constexpr auto invalid = "发布信息不完整，请稍后重试";
    try {
        auto tag = doc.value("tag_name", "");
        if (!tag.starts_with('v') || !versionNumber(tag.substr(1)) || doc.value("draft", true) ||
            doc.value("prerelease", true) || doc.value("html_url", "") != string(releases) + "tag/" + tag ||
            !doc.at("assets").is_array())
            throw std::runtime_error(invalid);
        Release release{tag.substr(1), {}, 0};
        for (const auto& asset : doc.at("assets")) {
            if (asset.value("name", "") != nameOf(release.version))
                continue;
            if (release.bytes || asset.value("state", "") != "uploaded" || !asset.at("size").is_number_integer() ||
                asset.value("browser_download_url", "") != string(releases) + assetPath(release.version))
                throw std::runtime_error(invalid);
            const auto digest = asset.value("digest", "");
            release.bytes = asset.at("size").get<size_t>();
            if (!release.bytes || release.bytes > maxZip || !digest.starts_with("sha256:") || digest.size() != 71 ||
                digest.find_first_not_of("0123456789abcdef", 7) != string::npos)
                throw std::runtime_error(invalid);
            release.hash = digest.substr(7);
        }
        if (!release.bytes)
            throw std::runtime_error("此版本缺少 Windows x64 更新包");
        return release;
    } catch (const json::exception&) {
        throw std::runtime_error(invalid);
    }
}
Release latest(std::stop_token stop) {
    auto body = fetch(L"api.github.com", L"/repos/EmberVers/CueFrame/releases/latest", 512 * 1024, stop);
    return parseRelease(json::parse(body, nullptr, false));
}
json checkLatest() {
    auto r = latest();
    return {{"current", CUEFRAME_VERSION},
            {"latest", r.version},
            {"size", r.bytes},
            {"available", versionNumber(r.version) > versionNumber(CUEFRAME_VERSION)},
            {"url", string(releases) + "tag/v" + r.version}};
}
string package(const Release& r, std::stop_token stop, const Progress& progress) {
    if (!versionNumber(r.version) || !r.bytes || r.bytes > maxZip)
        throw std::runtime_error("下载信息不完整");
    return fetch(L"github.com", L"/EmberVers/CueFrame/releases/" + wide(assetPath(r.version)), r.bytes, stop,
                 progress);
}
} // namespace cf::updates

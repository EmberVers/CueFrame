#include "board_links.h"
#include "board_process.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <charconv>

namespace cf::board {
namespace {
using View = std::string_view;
using Progress = std::function<void(const json&)>;
constexpr char unavailable[] = "未识别到可用的公开视频，请检查链接或访问权限";

void checkStop(std::stop_token stop) {
    if (stop.stop_requested())
        throw std::runtime_error("已取消");
}
string lower(string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    return s;
}
bool public4(const in_addr& addr) {
    const auto* p = reinterpret_cast<const uint8_t*>(&addr);
    const auto a = p[0], b = p[1], c = p[2];
    return a != 0 && a != 10 && a != 127 && a < 224 && !(a == 100 && b >= 64 && b <= 127) &&
           !(a == 169 && b == 254) && !(a == 172 && b >= 16 && b <= 31) &&
           !(a == 192 && (b == 168 || (b == 0 && (c == 0 || c == 2)) || (b == 88 && c == 99))) &&
           !(a == 198 && (b == 18 || b == 19 || (b == 51 && c == 100))) && !(a == 203 && b == 0 && c == 113) &&
           !(a == 168 && b == 63 && c == 129 && p[3] == 16);
}
bool public6(const in6_addr& addr) {
    const auto* p = addr.u.Byte;
    // Only global unicast. Exclude documentation, 6to4 and special-purpose prefixes.
    return (p[0] & 0xe0) == 0x20 && !(p[0] == 0x20 && p[1] == 2) &&
           !(p[0] == 0x20 && p[1] == 1 && (p[2] < 2 || (p[2] == 0xd && p[3] == 0xb8))) &&
           !(p[0] == 0x3f && p[1] == 0xff && p[2] < 0x10);
}
bool publicHost(string host) {
    if (host.empty() || host.size() > 253 || host.find('\0') != string::npos)
        return false;
    in_addr v4{};
    in6_addr v6{};
    if (InetPtonA(AF_INET, host.c_str(), &v4) == 1)
        return public4(v4);
    if (InetPtonA(AF_INET6, host.c_str(), &v6) == 1)
        return public6(v6);
    host = lower(host);
    // A letter-only TLD also rejects legacy numeric, hexadecimal and shortened IPv4 spellings.
    auto dot = host.rfind('.');
    if (dot == string::npos || dot + 3 > host.size() ||
        host.find_first_not_of("abcdefghijklmnopqrstuvwxyz", dot + 1) != string::npos)
        return false;
    for (auto suffix : {".localhost", ".local", ".localdomain", ".lan", ".home", ".internal", ".intranet", ".corp",
                        ".arpa", ".invalid", ".test", ".onion"})
        if (host.ends_with(suffix))
            return false;
    for (View s = host; !s.empty();) {
        auto label = s.substr(0, s.find('.'));
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-' ||
            label.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != View::npos)
            return false;
        s.remove_prefix(min(s.size(), label.size() + 1));
    }
    return true;
}
bool validUrl(const string& url, bool user) {
    if (url.size() > (user ? 8192u : 32768u) ||
        std::any_of(url.begin(), url.end(), [](unsigned char c) { return c <= 32 || c == 127 || c == '\\'; }))
        return false;
    auto parts = lower(url);
    View rest = parts;
    const bool tls = rest.starts_with("https://");
    if (!tls && !rest.starts_with("http://"))
        return false;
    rest.remove_prefix(tls ? 8 : 7);
    auto host = rest.substr(0, rest.find_first_of("/?#"));
    if (host.ends_with(tls ? ":443" : ":80"))
        host.remove_suffix(tls ? 4 : 3);
    if (host.starts_with('[') && host.ends_with(']') && host.find(':') != View::npos)
        host = host.substr(1, host.size() - 2);
    else if (host.find(':') != View::npos)
        return false;
    if (!publicHost(string(host)))
        return false;
    // Never send an account token pasted as part of a page URL. CDN signatures
    // obtained anonymously from a public format are not credentials of the user.
    if (user) {
        auto pos = rest.find_first_of("?#");
        if (pos != View::npos) {
            auto params = rest.substr(pos);
            while (!params.empty()) {
                params.remove_prefix(1);
                auto key = params.substr(0, params.find_first_of("=&#;?"));
                if (key.find('%') != View::npos || key == "access_token" || key == "auth" || key == "authorization" ||
                    key == "cookie" || key == "password" || key == "passwd" || key == "sessionid" ||
                    key == "session" || key == "api_key" || key == "apikey" || key == "refresh_token" ||
                    key == "token" || key == "oauth_token")
                    return false;
                params.remove_prefix(min(params.size(), params.find_first_of("&#;?")));
            }
        }
    }
    return true;
}

// Site extractors can follow redirects and request other origins. Checking only
// the pasted URL would let a second DNS lookup or a redirect reach the LAN.
// Use yt-dlp's remote-DNS SOCKS5 mode. This loopback endpoint only exists for
// this job, requires a fresh nonce, and connects directly to checked addresses.
struct Winsock {
    Winsock() {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data))
            throw std::runtime_error("无法初始化网络");
    }
    ~Winsock() { WSACleanup(); }
};
struct Socket {
    SOCKET fd;
    explicit Socket(SOCKET handle) : fd(handle) {}
    Socket(const Socket&) = delete;
    Socket(Socket&& other) noexcept : fd(std::exchange(other.fd, INVALID_SOCKET)) {}
    ~Socket() {
        if (fd != INVALID_SOCKET)
            closesocket(fd);
    }
};
bool sendAll(SOCKET s, const char* p, int n) {
    while (n > 0) {
        int written = send(s, p, n, 0);
        if (written <= 0)
            return false;
        n -= written;
        p += written;
    }
    return true;
}
bool bounded(SOCKET s) {
    DWORD ms = 1500;
    u_long flag = 0;
    return !ioctlsocket(s, FIONBIO, &flag) &&
           !setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<char*>(&ms), sizeof(ms)) &&
           !setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&ms), sizeof(ms));
}
void relay(SOCKET client, SOCKET web, std::stop_token stop) {
    std::array<char, 65536> buffer{};
    while (!stop.stop_requested()) {
        WSAPOLLFD pair[] = {{client, POLLRDNORM, 0}, {web, POLLRDNORM, 0}};
        if (WSAPoll(pair, 2, 80) < 0)
            return;
        for (int i = 0; i < 2; ++i) {
            if (!pair[i].revents)
                continue;
            int n = recv(pair[i].fd, buffer.data(), int(buffer.size()), 0);
            if (n <= 0 || !sendAll(pair[1 - i].fd, buffer.data(), n))
                return;
        }
    }
}
// Windows rejects a synchronous GetAddrInfoExW with a timeout. Keep every
// argument alive until the asynchronous lookup completes, including on cancel.
auto resolve(const string& host, int port, std::stop_token stop) {
    using Addresses = std::unique_ptr<ADDRINFOEXW, decltype(&FreeAddrInfoExW)>;
    const auto name = wide(host), service = std::to_wstring(port);
    ADDRINFOEXW hints{}, *addresses = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    OVERLAPPED pending{};
    HANDLE cancel = nullptr;
    pending.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!pending.hEvent)
        return Addresses(nullptr, FreeAddrInfoExW);
    auto rc = GetAddrInfoExW(name.c_str(), service.c_str(), NS_DNS, nullptr, &hints, &addresses, nullptr, &pending,
                             nullptr, &cancel);
    if (rc == WSA_IO_PENDING) {
        auto until = GetTickCount64() + 6000;
        while (WaitForSingleObject(pending.hEvent, 80) == WAIT_TIMEOUT) {
            if (stop.stop_requested() || GetTickCount64() >= until) {
                GetAddrInfoExCancel(&cancel);
                WaitForSingleObject(pending.hEvent, INFINITE);
                break;
            }
        }
        rc = GetAddrInfoExOverlappedResult(&pending);
    }
    CloseHandle(pending.hEvent);
    Addresses result(addresses, FreeAddrInfoExW);
    if (rc != 0)
        result.reset();
    return result;
}
void serve(SOCKET client, const string& nonce, std::stop_token stop) {
    auto read = [&](int n) {
        string s(n, '\0');
        if (n <= 0 || n > 255 || recv(client, s.data(), n, MSG_WAITALL) != n)
            throw std::runtime_error("无效连接");
        return s;
    };
    auto byte = [&]() { return static_cast<unsigned char>(read(1)[0]); };
    if (!bounded(client) || byte() != 5 || read(byte()).find('\2') == string::npos || !sendAll(client, "\5\2", 2) ||
        byte() != 1 || read(byte()) != "cf" || read(byte()) != nonce || !sendAll(client, "\1\0", 2) ||
        read(3) != string("\5\1\0", 3))
        return;
    auto type = byte();
    string host;
    if (type == 3)
        host = read(byte());
    else if (type == 1 || type == 4) {
        auto raw = read(type == 1 ? 4 : 16);
        char address[INET6_ADDRSTRLEN]{};
        if (!InetNtopA(type == 1 ? AF_INET : AF_INET6, raw.data(), address, sizeof(address)))
            return;
        host = address;
    } else
        return;
    int port = byte() * 256;
    port += byte();
    if ((port != 80 && port != 443) || !publicHost(host))
        return;
    auto addresses = resolve(host, port, stop);
    for (auto ai = addresses.get(); ai && !stop.stop_requested(); ai = ai->ai_next) {
        auto addr = ai->ai_addr;
        if (!addr || !(ai->ai_family == AF_INET
                           ? public4(reinterpret_cast<sockaddr_in*>(addr)->sin_addr)
                           : ai->ai_family == AF_INET6 && public6(reinterpret_cast<sockaddr_in6*>(addr)->sin6_addr)))
            continue;
        Socket web(socket(ai->ai_family, SOCK_STREAM, IPPROTO_TCP));
        u_long mode = 1;
        if (ioctlsocket(web.fd, FIONBIO, &mode))
            continue;
        if (connect(web.fd, addr, int(ai->ai_addrlen))) {
            if (WSAGetLastError() != WSAEWOULDBLOCK)
                continue;
            WSAPOLLFD p{web.fd, POLLWRNORM, 0};
            for (int i = 0; i < 40 && !stop.stop_requested() && WSAPoll(&p, 1, 80) == 0; ++i) {
            }
            if (!(p.revents & POLLWRNORM) || (p.revents & (POLLERR | POLLHUP | POLLNVAL)))
                continue;
        }
        if (bounded(web.fd) && sendAll(client, "\5\0\0\1\0\0\0\0\0\0", 10))
            relay(client, web.fd, stop);
        return;
    }
}
class WebRoute {
    Winsock wsa;
    Socket listener{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    string nonce = token();
    std::jthread worker;
    struct Task {
        std::shared_ptr<std::atomic_bool> done;
        std::jthread thread;
    };
    void run(std::stop_token stop) {
        vector<Task> active;
        while (!stop.stop_requested()) {
            WSAPOLLFD p{listener.fd, POLLRDNORM, 0};
            if (WSAPoll(&p, 1, 80) <= 0)
                continue;
            Socket client(accept(listener.fd, nullptr, nullptr));
            std::erase_if(active, [](auto& job) { return job.done->load(); });
            if (client.fd == INVALID_SOCKET || active.size() >= 12)
                continue;
            auto done = std::make_shared<std::atomic_bool>(false);
            active.push_back({done, std::jthread([this, done, client = std::move(client)](std::stop_token child) {
                                  try {
                                      serve(client.fd, nonce, child);
                                  } catch (...) {
                                  }
                                  *done = true;
                              })});
        }
        for (auto& task : active)
            task.thread.request_stop();
    }

  public:
    wstring proxy;
    WebRoute() {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int n = sizeof(local);
        u_long flag = 1;
        BOOL exclusive = TRUE;
        if (listener.fd == INVALID_SOCKET ||
            setsockopt(listener.fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<char*>(&exclusive),
                       sizeof(exclusive)) ||
            bind(listener.fd, reinterpret_cast<sockaddr*>(&local), n) ||
            getsockname(listener.fd, reinterpret_cast<sockaddr*>(&local), &n) || listen(listener.fd, 12) ||
            ioctlsocket(listener.fd, FIONBIO, &flag))
            throw std::runtime_error("无法启动安全连接");
        proxy = L"socks5h://cf:" + wide(nonce) + L"@127.0.0.1:" + std::to_wstring(ntohs(local.sin_port));
        worker = std::jthread([this](std::stop_token stop) {
            try {
                run(stop);
            } catch (...) {
            }
        });
    }
};

string text(const json& obj, const char* key) {
    auto it = obj.find(key);
    return it != obj.end() && it->is_string() ? it->get<string>() : string{};
}
bool flagged(const json& obj, const char* key) {
    auto it = obj.find(key);
    return it != obj.end() && !it->is_null() && *it != false;
}
struct Stream {
    string url, ext;
    json headers = json::object();
    bool split = false;
};
struct Page {
    string title;
    std::map<int, Stream, std::greater<int>> video;
    Stream audio;
};
void headers(Stream& stream, const json& item) {
    auto h = item.find("http_headers");
    if (h == item.end() || !h->is_object())
        return;
    // Never forward the extractor's cookie jar, authorization or proxy headers.
    for (auto key : {"User-Agent", "Accept", "Accept-Language", "Referer", "Origin"}) {
        auto value = text(*h, key);
        if (value.empty() || value.size() > 2048 || value.find_first_of("\r\n\0", 0, 3) != string::npos)
            continue;
        if ((View(key) == "Referer" || View(key) == "Origin") && !publicLink(value))
            continue;
        stream.headers[key] = value;
    }
}
Page parse(const string& raw) {
    auto j = json::parse(raw, nullptr, false);
    if (!j.is_object())
        throw std::runtime_error(unavailable);
    const auto available = text(j, "availability"), type = text(j, "_type");
    const auto age = j.find("age_limit");
    if ((!type.empty() && type != "video") || (!available.empty() && available != "public") ||
        flagged(j, "has_drm") || flagged(j, "is_live") ||
        (age != j.end() && age->is_number() && age->get<double>() >= 18))
        throw std::runtime_error(unavailable);
    Page page;
    page.title = text(j, "title");
    if (page.title.empty())
        page.title = "网络视频";
    if (page.title.size() > 512) {
        size_t n = 512;
        while ((page.title[n] & 0xc0) == 0x80)
            --n;
        page.title.resize(n);
    }
    for (auto& c : page.title)
        if (uint8_t(c) < 32)
            c = ' ';
    auto add = [&](const json& f) {
        Stream file{text(f, "url"), lower(text(f, "ext"))};
        const auto protocol = text(f, "protocol");
        const auto access = text(f, "availability");
        if ((!access.empty() && access != "public") || flagged(f, "has_drm") || flagged(f, "is_live") ||
            f.contains("fragments") || (!protocol.empty() && protocol != "https" && protocol != "http") ||
            !validUrl(file.url, false))
            return;
        headers(file, j);
        headers(file, f);
        if (text(f, "vcodec") == "none") {
            if (text(f, "acodec") != "none" && (file.ext == "m4a" || file.ext == "mp4" || file.ext == "webm") &&
                (file.ext != "webm" || page.audio.ext != "m4a"))
                page.audio = std::move(file);
            return;
        }
        if (file.ext != "mp4" && file.ext != "webm" && file.ext != "mov" && file.ext != "mkv" && file.ext != "m4v")
            return;
        file.split = text(f, "acodec") == "none";
        auto h = f.find("height");
        const double height = h != f.end() && h->is_number() ? h->get<double>() : 0;
        if (!(height >= 0 && height <= 32768))
            return;
        auto& current = page.video[int(height)];
        // Extractor formats arrive in increasing preference order. At the same
        // resolution prefer MP4 and a complete track over a separate stream.
        auto rank = [](const Stream& s) { return 2 * (s.ext == "mp4") + !s.split; };
        if (current.url.empty() || rank(file) >= rank(current))
            current = std::move(file);
    };
    auto formats = j.find("formats");
    if (formats != j.end() && formats->is_array()) {
        for (const auto& f : *formats)
            add(f);
    } else
        add(j);
    if (page.video.empty())
        throw std::runtime_error(unavailable);
    return page;
}
vector<wstring> arguments(const WebRoute& route) {
    return {L"--ignore-config",
            L"--no-plugin-dirs",
            L"--no-remote-components",
            L"--no-js-runtimes",
            L"--no-cache-dir",
            L"--no-cookies",
            L"--no-cookies-from-browser",
            L"--xff",
            L"never",
            L"--no-playlist",
            L"--playlist-items",
            L"1",
            L"--no-check-formats",
            L"--no-warnings",
            L"--encoding",
            L"utf-8",
            L"--socket-timeout",
            L"12",
            L"--retries",
            L"1",
            L"--extractor-retries",
            L"1",
            L"--proxy",
            route.proxy};
}
fs::path downloader() {
    auto exe = tool("yt-dlp");
    if (exe.empty())
        throw std::runtime_error("需要先准备网络视频组件");
    return exe;
}
Page inspect(const string& url, std::stop_token stop, bool verifyDirect = false) {
    checkStop(stop);
    if (!publicLink(url))
        throw std::runtime_error("仅支持不含账户凭据的公开 HTTP 或 HTTPS 网址");
    // A pasted .mp4 can be bookmarked offline. An explicit recognition
    // must ask the extractor about the actual response, not trust a suffix.
    auto path = url.substr(0, url.find_first_of("?#"));
    if (!verifyDirect && lower(path).ends_with(".mp4") && path.find('/', path.find("://") + 3) != string::npos) {
        Page direct;
        direct.title = path.substr(path.rfind('/') + 1);
        direct.video[0] = Stream{url, "mp4"};
        return direct;
    }
    auto exe = downloader();
    WebRoute route;
    auto args = arguments(route);
    args.insert(args.end(), {L"--simulate", L"--dump-single-json", L"--", wide(url)});
    auto r = runTool(exe, args, stop, 16 * 1024 * 1024, 50);
    checkStop(stop);
    if (r.code) {
        // Never display extractor output: errors can include the full URL.
        const auto error = lower(std::move(r.err));
        if (error.find("http error 404") != string::npos || error.find("http error 410") != string::npos)
            throw std::runtime_error("视频链接已失效或不存在，请重新复制");
        if (error.find("http error 403") != string::npos || error.find("http error 401") != string::npos)
            throw std::runtime_error("网站限制访问，请换用公开的视频链接");
        if (error.find("timed out") != string::npos || error.find("unable to connect") != string::npos)
            throw std::runtime_error("无法连接视频网站，请检查网络后重试");
        throw std::runtime_error(unavailable);
    }
    return parse(r.out);
}

void progress(View line, const char* phase, const Progress& update) {
    if (!update || !line.starts_with("CF|"))
        return;
    line.remove_prefix(3);
    json result{{"phase", phase}};
    for (auto name : {"done", "total", "speed", "eta"}) {
        auto part = line.substr(0, line.find('|'));
        uint64_t value = 0;
        const auto end = part.data() + part.size();
        const auto [ptr, ec] = std::from_chars(part.data(), end, value);
        if (ec == std::errc{} && ptr == end && value <= 9007199254740991ull &&
            (value || View(name) == "done" || View(name) == "eta"))
            result[name] = value;
        line.remove_prefix(min(line.size(), part.size() + 1));
    }
    if (result.contains("done"))
        update(result);
}
struct Temporary {
    fs::path path;
    ~Temporary() {
        std::error_code ec;
        if (!path.empty())
            fs::remove(path, ec);
    }
};
uint64_t mediaSize(const fs::path& path) {
    std::error_code ec;
    auto flags = GetFileAttributesW(path.c_str());
    auto n = fs::file_size(path, ec);
    if (ec || !n || (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
        throw std::runtime_error("下载没有生成有效的媒体文件");
    // An expired link may respond with a login page and HTTP 200. Keep the
    // original card instead of replacing it with a saved HTML or JSON error.
    char bytes[8]{};
    std::ifstream input(path, std::ios::binary);
    const bool matroska = path.extension() == ".webm" || path.extension() == ".mkv";
    const View box(bytes + 4, 4);
    if (!input.read(bytes, sizeof(bytes)) || (matroska ? View(bytes, 4) != "\x1a\x45\xdf\xa3"
                                                       : box != "ftyp" && box != "moov" && box != "mdat" &&
                                                             box != "wide" && box != "free" && box != "skip"))
        throw std::runtime_error("网址没有返回可用的媒体文件，请检查链接是否失效");
    return n;
}
void fetch(const Stream& stream, const fs::path& dest, const char* phase, const WebRoute& route, std::stop_token stop,
           const Progress& update) {
    checkStop(stop);
    if (update)
        update({{"phase", phase}, {"done", 0}});
    // Create a minimal, single-stream descriptor ourselves. Never pass through
    // a page-supplied output path, postprocessor, manifest or fallback URL.
    Temporary descriptor{dest.parent_path() / "stream.json"};
    json safe{{"id", "clip"},      {"title", "clip"},
              {"url", stream.url}, {"protocol", lower(stream.url.substr(0, stream.url.find(':')))},
              {"ext", stream.ext}, {"http_headers", stream.headers}};
    writeFile(descriptor.path, safe.dump());
    auto args = arguments(route);
    args.insert(
        args.end(),
        {L"--downloader",
         L"native",
         L"--fixup",
         L"never",
         L"--no-continue",
         L"--no-part",
         L"--no-overwrites",
         L"--no-mtime",
         L"--newline",
         L"--progress",
         L"--progress-delta",
         L"0.2",
         L"--progress-template",
         L"download:CF|%(progress.downloaded_bytes)d|%(progress.total_bytes)d|%(progress.speed)d|%(progress.eta)d",
         L"--paths",
         dest.parent_path().native(),
         L"--output",
         dest.filename().native(),
         L"--load-info-json",
         descriptor.path.native()});
    auto r =
        runTool(downloader(), args, stop, 65536, 7200, [&](const string& line) { progress(line, phase, update); });
    checkStop(stop);
    if (r.code)
        throw std::runtime_error("下载中断或网址已失效，可稍后重试");
    auto bytes = mediaSize(dest);
    if (update)
        update({{"phase", phase}, {"done", bytes}, {"total", bytes}, {"eta", 0}});
}
json card(const Page& page) {
    vector<int> heights, merge;
    for (auto& [height, source] : page.video) {
        if (height)
            heights.push_back(height);
        if (source.split && !page.audio.url.empty())
            merge.push_back(height);
    }
    return {{"title", page.title}, {"heights", heights}, {"merge", merge}};
}
} // namespace

bool publicLink(const string& url) {
    return validUrl(url, true);
}
json probeLink(const string& url, std::stop_token stop) {
    return card(inspect(url, stop));
}
json recognizeLink(const string& url, std::stop_token stop) {
    return card(inspect(url, stop, true));
}
fs::path downloadLink(const string& url, int height, const fs::path& workDir, std::stop_token stop,
                      const Progress& update) {
    checkStop(stop);
    if (!workDir.is_absolute() || workDir.root_name().native().size() != 2 ||
        GetDriveTypeW(workDir.root_path().c_str()) == DRIVE_REMOTE ||
        (GetFileAttributesW(workDir.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) || !fs::is_directory(workDir) ||
        !fs::is_empty(workDir))
        throw std::runtime_error("需要独立的本机下载目录");
    auto page = inspect(url, stop, height != 0);
    auto it = height == 0 ? page.video.begin() : page.video.find(height);
    if (it == page.video.end())
        throw std::runtime_error("该清晰度已不可用，请重新识别");
    auto& selected = it->second;
    const bool split = selected.split && !page.audio.url.empty();
    const auto merger = split ? tool("ffmpeg") : fs::path{};
    if (split && merger.empty())
        throw std::runtime_error("需要先准备视频合并组件");
    auto dest = [&](const string& name) { return workDir / wide(name); };
    Temporary video{dest("video." + selected.ext)}, audio{split ? dest("audio." + page.audio.ext) : fs::path{}};
    {
        WebRoute route;
        fetch(selected, video.path, "video", route, stop, update);
        if (!split)
            return std::exchange(video.path, fs::path{});
        fetch(page.audio, audio.path, "audio", route, stop, update);
    }
    checkStop(stop);
    if (update)
        update({{"phase", "merge"}, {"done", 0}});
    const bool mp4 = selected.ext == "mp4" && (page.audio.ext == "m4a" || page.audio.ext == "mp4");
    Temporary output{dest(mp4 ? "merged.mp4" : "merged.mkv")};
    vector<wstring> args{L"-nostdin", L"-n", L"-loglevel", L"error"};
    for (auto& file : {video.path, audio.path})
        args.insert(args.end(), {L"-protocol_whitelist", L"file", L"-format_whitelist",
                                 L"mov,mp4,m4a,3gp,3g2,mj2,matroska,webm", L"-i", file.native()});
    args.insert(args.end(), {L"-map", L"0:v:0", L"-map", L"1:a:0", L"-c", L"copy", output.path.native()});
    auto r = runTool(merger, args, stop, 65536, 1200);
    checkStop(stop);
    if (r.code)
        throw std::runtime_error("视频和音频合并失败，可换一个清晰度重试");
    auto bytes = mediaSize(output.path);
    if (update)
        update({{"phase", "merge"}, {"done", bytes}, {"total", bytes}});
    return std::exchange(output.path, fs::path{});
}
} // namespace cf::board

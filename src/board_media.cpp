#include "board_media.h"
#include "board_process.h"
#include <charconv>

namespace cf::board {
namespace {
// Reject manifests and other demuxers that can open additional files, even with a misleading extension.
constexpr wchar_t formats[] = L"mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,avi,mpeg,mpegts,mpegvideo,flv,ogg,asf,"
                              L"gif,apng,h264,hevc,m4v,ivf,yuv4mpegpipe,mxf,dv,nut,rm";

bool local(const fs::path& file) {
    auto path = file.native();
    if (path.starts_with(L"\\\\?\\"))
        path.erase(0, 4);
    if (path.size() < 4 || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/') ||
        path.find(L':', 2) != wstring::npos || path.find(L'\0') != wstring::npos)
        return false;
    return GetDriveTypeW((path.substr(0, 2) + L"\\").c_str()) != DRIVE_REMOTE;
}

void requireSource(const fs::path& file) {
    std::error_code ec;
    if (!local(file) || !fs::is_regular_file(file, ec))
        throw std::runtime_error("请使用可读取的本机媒体文件");
}

void source(vector<wstring>& args, const fs::path& file) {
    args.insert(args.end(), {L"-protocol_whitelist", L"file", L"-format_whitelist", formats, L"-i", file.native()});
}

double number(std::string_view s, double fallback = 0) {
    double n = 0;
    auto result = std::from_chars(s.data(), s.data() + s.size(), n);
    return result.ec == std::errc() && result.ptr == s.data() + s.size() && std::isfinite(n) ? n : fallback;
}

double rateOf(const string& ratio) {
    auto split = ratio.find('/');
    if (split == string::npos)
        return 0;
    const auto d = number(ratio.substr(split + 1));
    return d > 0 ? number(ratio.substr(0, split)) / d : 0;
}

double field(std::string_view line, std::string_view key, double fallback = 0) {
    auto at = line.find(key);
    if (at == std::string_view::npos)
        return fallback;
    line.remove_prefix(at + key.size());
    return number(line.substr(0, line.find('|')), fallback);
}

wstring micros(double t) {
    return std::to_wstring(std::llround(t * 1'000'000));
}
} // namespace

json mediaInfo(const fs::path& file, std::stop_token stop) {
    requireSource(file);
    const auto exe = tool("ffprobe");
    vector<wstring> metadata{
        L"-v",
        L"error",
        L"-show_entries",
        L"stream=index,codec_type,codec_name,width,height,start_time,duration,avg_frame_rate,r_frame_rate,"
        L"time_base:stream_disposition=attached_pic:stream_side_data=rotation",
        L"-of",
        L"json"};
    source(metadata, file);
    auto head = runTool(exe, metadata, stop);
    auto meta = json::parse(head.out, nullptr, false);
    if (head.code || !meta.contains("streams"))
        throw std::runtime_error("无法读取视频或动图，请检查文件格式");
    json video;
    bool audio = false;
    for (const auto& stream : meta.at("streams")) {
        const auto type = stream.value("codec_type", "");
        audio |= type == "audio";
        if (type == "video" && video.is_null() &&
            !stream.value("disposition", json::object()).value("attached_pic", 0))
            video = stream;
    }
    if (video.is_null() || video.value("width", 0) < 1 || video.value("height", 0) < 1)
        throw std::runtime_error("没有可读取的视频画面");
    int w = video.at("width"), h = video.at("height"), id = video.at("index");
    for (const auto& item : video.value("side_data_list", json::array()))
        if (std::abs(item.value("rotation", 0)) % 180 == 90)
            std::swap(w, h);
    const auto codec = video.value("codec_name", "");
    const auto base = rateOf(video.value("time_base", ""));
    const auto average = rateOf(video.value("avg_frame_rate", ""));
    const auto nominal = rateOf(video.value("r_frame_rate", ""));
    if (!(base > 0))
        throw std::runtime_error("媒体时间基无效");

    // Frame order after decoding, including reordered B-frames. Packet counts and nominal FPS alone are insufficient.
    vector<wstring> index{L"-v",
                          L"error",
                          L"-select_streams",
                          std::to_wstring(id),
                          L"-show_entries",
                          L"frame=best_effort_timestamp,duration,pkt_duration:frame_side_data=",
                          L"-of",
                          L"compact=p=0:nk=0"};
    source(index, file);
    vector<double> times;
    double start = number(video.value("start_time", ""));
    double interval = 1. / (average > 0 ? average : nominal > 0 ? nominal : 30);
    bool ordered = true;
    auto probe = runTool(exe, index, stop, 65536, 7200, [&](const string& line) {
        if (!line.starts_with("best_effort_timestamp="))
            return;
        auto pts = field(line, "best_effort_timestamp=", NAN) * base;
        if (!std::isfinite(pts) || (!times.empty() && pts - start <= times.back())) {
            ordered = false;
            pts = times.empty() ? start : start + times.back() + interval;
        }
        if (times.empty())
            start = pts;
        times.push_back(pts - start);
        auto duration = field(line, "duration=") * base;
        if (duration > 0)
            interval = duration;
        else if (times.size() > 1)
            interval = times.back() - times[times.size() - 2];
    });
    if (probe.code || times.empty())
        throw std::runtime_error("无法解码视频帧");
    // A reordered packet's duration need not be how long that picture stays on screen.
    // Use the video track's own end (never the possibly longer container/audio duration).
    double duration = number(video.value("duration", ""));
    if (duration <= times.back())
        duration = times.back() + interval;
    double fps = times.size() / duration;
    bool constant = false;
    if (codec != "gif") {
        for (double candidate : {average, nominal, fps}) {
            if (candidate <= 0)
                continue;
            // Some containers round timestamps to milliseconds, including for exact 30/60 Hz footage.
            size_t i = 0;
            while (i < times.size() && std::abs(times[i] - i / candidate) <= base * .51 + 1e-8)
                ++i;
            if (i == times.size()) {
                constant = true;
                fps = candidate;
                break;
            }
        }
    }
    json info{{"width", w},           {"height", h},    {"fps", fps},        {"frames", times.size()},
              {"duration", duration}, {"audio", audio}, {"codec", codec},    {"gif", codec == "gif"},
              {"stream", id},         {"start", start}, {"ordered", ordered}};
    if (!constant)
        info["times"] = std::move(times);
    return info;
}

void renderMedia(const fs::path& file, const fs::path& out, const string& mode, int first, int last, const json& info,
                 std::stop_token stop) {
    requireSource(file);
    const bool still = mode == "frame", proxy = mode == "proxy";
    const bool gif = mode == "clip" && !_wcsicmp(out.extension().c_str(), L".gif");
    if (!local(out) || (!still && !proxy && mode != "clip") ||
        _wcsicmp(out.extension().c_str(), still ? L".png"
                                          : gif ? L".gif"
                                                : L".mp4"))
        throw std::runtime_error("导出格式不正确");
    const int frames = info.at("frames").get<int>();
    if (proxy) {
        first = 1;
        last = frames;
    } else if (still)
        last = first;
    if (first < 1 || last < first || last > frames)
        throw std::runtime_error("帧号超出素材范围");
    const double start = info.at("start"), fps = info.at("fps");
    const int stream = info.at("stream");
    auto time = [&](int n) -> double {
        if (n == frames)
            return info.at("duration").get<double>();
        return info.contains("times") ? info.at("times").at(n).get<double>() : n / fps;
    };
    const double from = start + time(first - 1), until = start + time(last);
    const auto count = last - first + 1;
    const auto exe = tool("ffmpeg");
    auto attempt = [&](bool seek) {
        vector<wstring> args{L"-v", L"error", L"-nostdin", L"-n", L"-copyts", L"-nostats", L"-progress", L"pipe:1"};
        wstring trim;
        if (seek) {
            // Pre-roll to decode the GOP. Cut between actual adjacent timestamps so a rounded seek
            // cannot skip the first requested frame. The second trim counts displayed frames.
            args.insert(args.end(), {L"-seek_timestamp", L"1", L"-ss", micros(from - 2.) + L"us"});
            double boundary = (from + start + time(first - 2)) * .5;
            trim = L"trim=start=" + micros(boundary) + L"us,trim=end_frame=" + std::to_wstring(count);
        } else {
            trim = L"trim=start_frame=" + std::to_wstring(first - 1) + L":end_frame=" + std::to_wstring(last);
        }
        source(args, file);
        args.insert(args.end(), {L"-map", L"0:" + std::to_wstring(stream), L"-map_metadata", L"-1", L"-map_chapters",
                                 L"-1", L"-vf"});
        trim += L",setpts=PTS-STARTPTS";
        if (still) {
            args.insert(args.end(), {trim, L"-frames:v", L"1", L"-c:v", L"png", L"-f", L"image2pipe"});
        } else if (gif) {
            // One palette per frame keeps memory bounded for long animations.
            auto delay = clamp(std::llround((time(last) - time(last - 1)) * 100), 1LL, 65535LL);
            args.insert(args.end(), {trim + L",split[a][b];[a]palettegen=stats_mode=single[p];[b][p]paletteuse=new=1",
                                     L"-c:v", L"gif", L"-fps_mode:v", L"passthrough", L"-enc_time_base:v", L"1:100",
                                     L"-final_delay", std::to_wstring(delay), L"-loop", L"0"});
        } else {
            // MP4 infers durations from adjacent timestamps, except on the last packet.
            auto tail = max(1LL, std::llround((time(last) - time(last - 1)) * 90000));
            auto finalDuration = L"setts=duration=if(eq(N\\," + std::to_wstring(count - 1) + L")\\," +
                                 std::to_wstring(tail) + L"\\,DURATION)";
            args.insert(args.end(), {trim + L",pad=ceil(iw/2)*2:ceil(ih/2)*2", L"-c:v", L"libx264", L"-pix_fmt",
                                     L"yuv420p", L"-preset", L"veryfast", L"-crf", proxy ? L"21" : L"17", L"-bf",
                                     L"0", L"-enc_time_base:v", L"1:90000", L"-fps_mode:v", L"passthrough", L"-bsf:v",
                                     finalDuration, L"-movflags", L"+faststart"});
            if (!proxy && info.at("audio").get<bool>()) {
                const wstring audio = L"atrim=start=" + micros(from) + L"us:end=" + micros(until) +
                                      L"us,asetpts=PTS-round(" + micros(from) + L"/1000000/TB)";
                args.insert(args.end(), {L"-map", L"0:a:0", L"-af", audio, L"-c:a", L"aac", L"-b:a", L"192k"});
            }
        }
        const auto temp = out.parent_path() / (wide(token()) + out.extension().native());
        args.push_back(temp.native());
        struct Cleanup {
            fs::path path;
            ~Cleanup() { DeleteFileW(path.c_str()); }
        } cleanup{temp};
        int written = 0;
        auto result = runTool(exe, args, stop, 65536, 7200, [&](const string& line) {
            if (line.starts_with("frame="))
                written = int(field(line, "frame="));
        });
        if (stop.stop_requested())
            throw std::runtime_error("已取消");
        if (result.code || written != count)
            return false;
        if (!MoveFileExW(temp.c_str(), out.c_str(), MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("保存失败，请检查文件是否已存在或目录是否可写");
        return true;
    };
    const bool seek =
        first > 1 && from > 3 && time(first - 1) > 3 && info.value("ordered", false) && !info.at("gif").get<bool>();
    if (!attempt(seek) && (!seek || !attempt(false)))
        throw std::runtime_error("媒体导出失败，请检查源文件、编码器和剩余空间");
}
} // namespace cf::board

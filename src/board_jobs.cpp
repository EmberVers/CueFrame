#include "board_jobs.h"
#include "board_links.h"
#include "board_media.h"
#include "board_process.h"
#include "board_store.h"
#include "board_tools.h"
#include "storage.h"
#include "surface.h"

namespace cf::board {
namespace {
void checkStop(std::stop_token stop) {
    if (stop.stop_requested())
        throw std::runtime_error("已取消");
}
json indexMedia(const string& key, std::stop_token stop) {
    const auto file = source(key);
    const auto cache = home() / "Index" / (key + ".json");
    auto info = json::parse(readFile(cache, 48 * 1024 * 1024), nullptr, false);
    if (info.is_object() && info.value("schema", 0) == 1)
        return info;
    info = mediaInfo(file, stop);
    info["schema"] = 1;
    try {
        writeFile(cache, info.dump());
    } catch (...) {
        // Indexes are disposable; failure to cache one does not break playback.
    }
    return info;
}
void imageAsPng(const fs::path& input, const fs::path& out) {
    if (extension(input) == ".png") {
        fs::copy_file(input, out);
        return;
    }
    Gdiplus::Bitmap image(input.c_str());
    if (image.GetLastStatus() != Gdiplus::Ok || !image.GetWidth() || !image.GetHeight() ||
        uint64_t(image.GetWidth()) * image.GetHeight() > 120000000)
        throw std::runtime_error("无法转换图片，请尝试导出当前画面");
    static constexpr CLSID encoder{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
    if (image.Save(out.c_str(), &encoder) != Gdiplus::Ok)
        throw std::runtime_error("无法写入 PNG");
}
void exportOne(const json& item, const fs::path& path, std::stop_token stop) {
    auto key = item.at("key").get<string>();
    auto file = source(key);
    auto action = item.value("mode", "original");
    if (action == "original") {
        fs::copy_file(file, path);
        return;
    }
    if (action == "frame" && mediaType(extension(file)) == "image") {
        imageAsPng(file, path);
        return;
    }
    if (action != "frame" && action != "clip" && action != "proxy")
        throw std::runtime_error("未知的导出操作");
    auto info = indexMedia(key, stop);
    int first = item.value("first", 1);
    renderMedia(file, path, action, first, item.value("last", first), info, stop);
}
void saveExport(const fs::path& src, const fs::path& dest) {
    if (extension(dest) != extension(src) || !dest.is_absolute())
        throw std::runtime_error("目标文件格式不匹配");
    const auto temp = dest.parent_path() / (wide(token()) + L".tmp");
    if (!CopyFileW(src.c_str(), temp.c_str(), TRUE))
        throw std::runtime_error("无法写入目标文件");
    if (!MoveFileExW(temp.c_str(), dest.c_str(), MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(temp.c_str());
        throw std::runtime_error("目标文件正在使用或不可写");
    }
}
json render(const Request& job, std::stop_token stop, const std::function<void(const json&)>& progress) {
    auto& args = job.args;
    const auto& items = args.at("items");
    auto intent = args.value("op", "");
    if (!items.is_array() || items.empty() || items.size() > maxItems || (intent != "copy" && items.size() != 1))
        throw std::runtime_error("请选择要处理的素材");
    json result{{"copies", json::array()}};
    size_t count = 0;
    for (const auto& item : items) {
        checkStop(stop);
        auto key = item.at("key").get<string>();
        auto ext = extension(source(key));
        auto mode = item.value("mode", "original");
        const auto suffix = mode == "original"                ? ext
                            : mode == "frame"                 ? ".png"
                            : mode == "clip" && ext == ".gif" ? ".gif"
                                                              : ".mp4";
        auto file = exports() / (token() + suffix);
        try {
            exportOne(item, file, stop);
            checkStop(stop);
            if (intent == "copy") {
                result["copies"].push_back(utf8(file.filename().native()));
                if (items.size() == 1 && mediaType(suffix) == "image") {
                    if (suffix == ".png")
                        result["image"] = result["copies"][0];
                    else {
                        auto png = exports() / (token() + ".png");
                        try {
                            imageAsPng(file, png);
                            result["image"] = utf8(png.filename().native());
                        } catch (...) {
                            // The original file can still be pasted in Explorer.
                        }
                    }
                }
            } else {
                if (intent == "export")
                    saveExport(file, job.dest);
                else {
                    auto newKey = ingest(file, stop);
                    result["asset"] = asset(newKey, mode == "frame" ? "取帧.png" : "预览.mp4");
                }
                std::error_code ec;
                fs::remove(file, ec);
            }
            progress({{"done", ++count}, {"total", items.size()}});
        } catch (...) {
            std::error_code ec;
            fs::remove(file, ec);
            throw;
        }
    }
    return result;
}
} // namespace

json capabilities() {
    return {{"video", !tool("ffprobe").empty() && !tool("ffmpeg").empty()}, {"links", !tool("yt-dlp").empty()}};
}
json execute(const Request& job, std::stop_token stop, const std::function<void(const json&)>& progress) {
    const json& j = job.args;
    auto op = j.at("op").get<string>();
    checkStop(stop);
    if (op == "restore") {
        try {
            cleanup();
        } catch (...) {
        }
        auto res = restore();
        res["tools"] = capabilities();
        return res;
    }
    if (op == "save") {
        pack(job.dest, j.at("doc"), stop, [&](int pct) { progress({{"percent", pct}}); });
        return {{"file", utf8(job.dest.native())}};
    }
    if (op == "import" || op == "open" || op == "relink") {
        if (job.files.size() == 1 && (extension(job.files[0]) == ".frameref" || extension(job.files[0]) == ".pur")) {
            if (op != "open")
                throw std::runtime_error("请用「打开画板」导入画板文件");
            auto file = job.files.at(0);
            auto doc = load(file, stop);
            // Converted boards require Save As. Never turn opening an external
            // board into an in-place rewrite of unsupported features.
            const bool imported = extension(file) == ".pur" || doc.value("imported", false);
            doc.erase("imported");
            return {{"doc", std::move(doc)},
                    {"file", imported ? "" : utf8(file.native())},
                    {"dirty", imported},
                    {"tools", capabilities()}};
        }
        if (job.files.empty() || job.files.size() > maxItems || op == "open")
            throw std::runtime_error("请选择素材文件");
        json items = json::array(), rejected = json::array();
        size_t i = 0;
        for (auto& file : job.files) {
            checkStop(stop);
            auto name = utf8(file.filename().native());
            try {
                items.push_back(asset(ingest(file, stop), name));
            } catch (const std::exception&) {
                rejected.push_back(name);
            }
            progress({{"done", ++i}, {"total", job.files.size()}});
        }
        checkStop(stop);
        if (items.empty())
            throw std::runtime_error("没有可读取的图片或视频，请检查文件和格式");
        return {{"assets", items}, {"rejected", rejected}};
    }
    if (op == "index")
        return indexMedia(j.at("key").get<string>(), stop);
    if (op == "copy" || op == "render" || op == "export")
        return render(job, stop, progress);
    if (op == "prepare") {
        prepareTools(j.at("kind").get<string>(), stop, [&](int pct) { progress({{"percent", pct}}); });
        return capabilities();
    }
    if (op == "probe")
        return probeLink(j.at("url").get<string>(), stop);
    if (op == "download") {
        Scratch work;
        auto file = downloadLink(j.at("url").get<string>(), j.at("height").get<int>(), work.path, stop, progress);
        if (file.parent_path() != work.path)
            throw std::runtime_error("下载位置无效");
        return {{"asset", asset(ingest(file, stop), "网络视频" + extension(file))}};
    }
    throw std::runtime_error("画板操作不可用");
}
} // namespace cf::board

#include "studio.h"
#include "board_links.h"
#include "board_process.h"
#include "board_tools.h"

namespace cf {
namespace {
// Take a bounded snapshot on the triggering gesture. Neither the worker nor
// the renderer gets the rest of the clipboard or polls for future changes.
#ifndef CUEFRAME_CHECKS
wstring readClipboardText(HWND owner) {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT))
        return {};
    if (!OpenClipboard(owner))
        throw std::runtime_error("剪贴板正忙，请再试一次");
    struct Close {
        ~Close() { CloseClipboard(); }
    } close;
    auto handle = GetClipboardData(CF_UNICODETEXT);
    if (!handle)
        throw std::runtime_error("无法读取剪贴板，请重新复制");
    const size_t count = GlobalSize(handle) / sizeof(wchar_t);
    if (!count || count > 128 * 1024)
        throw std::runtime_error("请单独复制视频链接");
    const auto* text = static_cast<const wchar_t*>(GlobalLock(handle));
    if (!text)
        throw std::runtime_error("无法读取剪贴板，请重新复制");
    struct Unlock {
        HGLOBAL handle;
        ~Unlock() { GlobalUnlock(handle); }
    } unlock{handle};
    return wstring(text, std::find(text, text + count, L'\0'));
}
#endif

string firstPublicUrl(const wstring& text) {
    constexpr std::wstring_view separators = L" \r\n\t\v\f<>\"'，。！？；【】、\u00a0\u200b\u3000“”‘’";
    constexpr std::wstring_view trailing = L".,!;:)]}）》」』";
    for (auto i = text.find_first_of(L"hH"); i != wstring::npos; i = text.find_first_of(L"hH", i + 1)) {
        if ((i && text[i - 1] < 128 && iswalnum(text[i - 1])) ||
            (_wcsnicmp(text.c_str() + i, L"https://", 8) && _wcsnicmp(text.c_str() + i, L"http://", 7)))
            continue;
        auto end = min(text.size(), text.find_first_of(separators, i));
        while (end > i && trailing.find(text[end - 1]) != wstring::npos)
            --end;
        if (end - i > 8192)
            throw std::runtime_error("视频网址过长，请复制公开分享链接");
        auto url = utf8(std::wstring_view(text).substr(i, end - i));
        if (!board::publicLink(url))
            throw std::runtime_error("链接无效，请复制公开的视频网址");
        return url;
    }
    throw std::runtime_error("剪贴板里没有视频链接");
}
} // namespace

void Studio::recognizeHint(const string& message) {
#ifdef CUEFRAME_CHECKS
    recognitionMessage = message;
#endif
    feedbackUntil = GetTickCount64() + 3500;
    hint(message);
}

void Studio::recognizeClipboard() {
    if (!webReady || closing || overlay)
        return;
    if (recognition.joinable()) {
        recognition.request_stop();
        recognizeHint("已取消识别");
        return;
    }
    if (!canSwitch() || protectTool() || desk.busy() || !desk.requested.empty() || updateProcess) {
        recognizeHint("请先完成当前操作，再识别链接");
        return;
    }
    try {
#ifdef CUEFRAME_CHECKS
        if (!testClipboardText)
            return;
        const auto url = firstPublicUrl(testClipboardText());
#else
        const auto url = firstPublicUrl(readClipboardText(hwnd));
#endif
        recognition = std::jthread([this, url](std::stop_token stop) {
            json result{{"event", "recognized"}};
            try {
#ifdef CUEFRAME_CHECKS
                if (!testLinkProbe)
                    throw std::runtime_error("缺少测试数据");
                auto card = testLinkProbe(url, stop);
#else
                if (board::tool("yt-dlp").empty()) {
                    post({{"event", "recognizeProgress"}, {"text", "首次使用，正在准备识别组件…"}});
                    board::prepareTools("links", stop, [this, last = -1](int pct) mutable {
                        if (pct / 10 != last) {
                            last = pct / 10;
                            post({{"event", "recognizeProgress"},
                                  {"text",
                                   pct == 100 ? "正在识别视频…" : "正在准备识别组件 " + std::to_string(pct) + "%"}});
                        }
                    });
                }
                auto card = board::recognizeLink(url, stop);
#endif
                card["url"] = url;
                result["card"] = std::move(card);
            } catch (const fs::filesystem_error&) {
                result["error"] = "无法准备识别组件，请检查本地存储";
            } catch (const std::runtime_error& e) {
                result["error"] = e.what();
            } catch (...) {
                result["error"] = "未识别到视频，请检查链接后重试";
            }
            post(std::move(result));
        });
        send({{"event", "recognizing"}, {"value", true}});
        recognizeHint("正在识别视频…");
    } catch (const std::exception& e) {
        recognizeHint(e.what());
    }
}

void Studio::finishRecognition(const json& result) {
    if (!recognition.joinable())
        return;
    const auto cancelled = recognition.get_stop_token().stop_requested();
    recognition.join();
    if (closing)
        return;
    send({{"event", "recognizing"}, {"value", false}});
    if (cancelled || overlay)
        return;
    if (result.contains("error")) {
        recognizeHint(result.at("error").get<string>());
        return;
    }
    if (!canSwitch() || protectTool() || desk.busy() || !desk.requested.empty()) {
        recognizeHint("画板正忙，请稍后重新识别");
        return;
    }
    feedbackUntil = 0;
    KillTimer(hwnd, updateHintTimer);
    bubbleTip.hide();
    showBoard({{"recognized", result.at("card")}});
}
} // namespace cf

#include "common.h"
#include "controls.h"
#include "surface.h"
#include "ink_checks.h"
#include "media.h"
#include "audio.h"
#include "desktop.h"
#include "timeline.h"
#include "storage.h"
#include "fixtures.h"
#include "studio_test.h"
#include "clipboard_fixture.h"
#include "board_host.h"
#include "window_fixture.h"
#include "update_fixture.h"
#include "board_media.h"
#include "board_pur.h"
#include "board_tools.h"
#include "board_storage.h"
namespace cf {
void setTestRoot(const fs::path&);
}
using namespace cf;
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR args, int) {
    if (wstring(args) == L"--web" || wstring(args) == L"--board-web")
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto dir = executable().parent_path() / L"check";
    setTestRoot(dir / L"sandbox");
    if (wstring(args) == L"--board-web") {
        json doc;
        try {
            Runtime rt;
            StudioProbe::boardDesktop(dir / L"board-host", doc);
        } catch (const std::exception& e) {
            doc["error"] = e.what();
        }
        writeFile(dir / L"board-web.json", doc.dump(2));
        return doc.contains("error");
    }
    if (wstring(args).starts_with(L"--board-storage "))
        return cf::board::checkStorage();
    if (wstring(args).starts_with(L"--board-tools "))
        return cf::board::checkTools();
    if (wstring(args).starts_with(L"--board-media "))
        return cf::board::checkMedia();
    if (wstring(args).starts_with(L"--board-pur "))
        return cf::board::checkPur();
    if (wstring(args) == L"--relay-cli" || wstring(args) == L"--relay-mcp") {
        auto id = readJson(dir / "update-test.json").value("sandbox", "");
        if (!validToken(id))
            return 3;
        setTestRoot(dir / L"update-checks" / id);
        return updates::checkRelay(wstring(args) == L"--relay-mcp");
    }
    if (wstring(args) == L"--update-test" || wstring(args) == L"--update-online")
        return checkUpdatePackage(dir, wstring(args) == L"--update-online");
    if (wstring(args).starts_with(L"--control ")) {
        int count{};
        auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!argv || count < 4 || !validToken(utf8(argv[2])))
            return 3;
        setTestRoot(dir / L"instances" / argv[2] / L"data");
        wstring command = argv[3];
        vector<string> parts;
        for (int i = 4; i < count; ++i)
            parts.push_back(utf8(argv[i]));
        LocalFree(argv);
        if (command == L"--cli")
            return cli(parts);
        if (command == L"--mcp")
            return serve();
        if (command == L"--seed") {
            auto make = [](bool pinned, bool expired) {
                auto p = clipName(false);
                writeFile(p, "test history");
                auto saved = keep(p, pinned);
                if (expired) {
                    auto index = data() / L"Retention" / (saved.filename().wstring() + L".json");
                    auto j = readJson(index);
                    j["expires"] = unixSeconds() - 1;
                    writeFile(index, j.dump());
                }
            };
            make(false, true);
            make(false, false);
            make(true, false);
            writeFile(clips() / clipName(true).filename(), "legacy");
            writeFile(clipName(false), "private draft");
            return 0;
        }
        return 3;
    }
    if (wstring(args).starts_with(L"--instance ")) {
        int count{};
        auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!argv || count != 6)
            return 3;
        try {
            auto result =
                StudioProbe::instance(dir, utf8(argv[2]), _wtoi(argv[3]), utf8(argv[4]), _wtoi(argv[5]) != 0);
            LocalFree(argv);
            return result;
        } catch (const std::exception& e) {
            writeFile(dir / (std::to_wstring(GetCurrentProcessId()) + L"-instance-error.txt"), e.what());
            return 2;
        }
    }
    if (wstring(args) == L"--clipboard") {
        json doc;
        try {
            // A private desktop also keeps the hidden test owner off the real screen.
            auto desktop =
                CreateDesktopW((L"CueFrameCopy" + wide(token())).c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
            require(desktop && SetThreadDesktop(desktop), "no isolated desktop");
            setTestRoot(dir / L"clipboard" / wide(token()) / L"合成素材");
            Runtime rt;
            ClipboardProbe::test(dir, doc);
        } catch (const std::exception& e) {
            doc["error"] = e.what();
        }
        writeFile(dir / L"clipboard.json", doc.dump(2));
        return doc.contains("error");
    }
    if (wstring(args) == L"--affinity") {
        json doc;
        try {
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            Runtime rt;
            checkSurfaceExclusion(doc);
        } catch (const std::exception& e) {
            doc["error"] = e.what();
        }
        writeFile(dir / L"affinity.json", doc.dump(2));
        return doc.contains("error");
    }
    if (wstring(args) == L"--window") {
        json doc;
        try {
            Runtime rt;
            nativeWindowTest(dir, doc);
        } catch (const std::exception& e) {
            doc["error"] = e.what();
        }
        writeFile(dir / L"window.json", doc.dump(2));
        return doc.contains("error");
    }
    if (wstring(args) == L"--web") {
        json doc;
        try {
            Runtime rt;
            StudioProbe::test(dir, doc);
        } catch (const std::exception& e) {
            doc["error"] = e.what();
        }
        writeFile(dir / L"web.json", doc.dump(2));
        return doc.contains("error");
    }
    if (wstring(args) == L"--audition") {
        json doc;
        try {
            Runtime rt;
            checkAudition(doc);
        } catch (const std::exception& e) {
            doc["error"] = e.what();
        }
        writeFile(dir / L"audition.json", doc.dump(2));
        return doc.contains("error");
    }
    if (wstring(args) == L"--state") {
        json doc;
        try {
            Runtime rt;
            testState(doc);
        } catch (const std::exception& e) {
            doc["error"] = e.what();
        }
        writeFile(dir / L"state.json", doc.dump(2));
        return doc.contains("error");
    }
    if (wstring(args).starts_with(L"--sync")) {
        json r;
        try {
            Runtime rt;
            r = verifyTimeline(dir, wstring(args) == L"--sync60" ? 60 : 30, wstring(args) != L"--sync-sw",
                               wstring(args) == L"--sync60" ? 1920 : 960);
        } catch (const std::exception& e) {
            r["error"] = e.what();
        }
        writeFile(dir / (wstring(args).substr(2) + L".json"), r.dump(2));
        return r.contains("error");
    }
    if (wstring(args) == L"--overlay") {
        json doc;
        try {
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            auto session =
                CreateDesktopW((L"CueFrameTest" + wide(token())).c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
            if (!session || !SetThreadDesktop(session))
                throw std::runtime_error("No isolated Win32 test desktop available");
            Runtime rt;
            checkInk();
            doc["inkMovie"] = checkInkMovie(dir);
            Harness::smoke(dir, doc);
        } catch (const std::exception& e) {
            doc["error"] = e.what();
        }
        writeFile(dir / L"desktop.json", doc.dump(2));
        return doc.contains("error");
    }
    try {
        Runtime runtime;
        fs::create_directories(dir);
        Settings s;
        s.fps = 30;
        auto path = dir / (wide(token()) + L".mp4");
        Movie m(path, 640, 360, s, false);
        Mixer mix(s);
        Surface pic(640, 360);
        vector<float> src(1600);
        vector<int16_t> pcm(1600);
        double peak = 0;
        for (int i = 0; i < 90; ++i) {
            for (int j = 0; j < 1600; ++j)
                src[j] = float((i == 60 ? .8 : .011) * sin((i * 1600 + j) * 2 * 3.14159265 * 600 / rate));
            auto l = mix.process(src, {}, pcm);
            if (i > 10 && i < 60)
                peak = max(peak, double(l.peak));
            {
                Gdiplus::Graphics g(pic.dc);
                g.Clear(0xff172535);
                Gdiplus::SolidBrush b(0xff6bdac4);
                g.FillRectangle(&b, i * 5, 120, 110, 96);
                label(g, L"CueFrame · 麦克风测试", 0, 8, 640, 70, 24);
            }
            if (i == 10)
                pic.png(dir / L"frame.png");
            m.frame(pic, i * second / 30, (i + 1) * second / 30 - i * second / 30);
            m.audio(pcm, i * 1600);
        }
        m.close();
        writeFile(dir / L"result.json", json{{"config", s.serialize()},
                                             {"peak", peak},
                                             {"fragmented", m.fragmented},
                                             {"file", utf8(path.native())}}
                                            .dump(2));
        return 0;
    } catch (const std::exception& e) {
        writeFile(dir / L"result.json", json{{"error", e.what()}}.dump());
        return 1;
    }
}

#pragma once
#include "recorder.h"
namespace cf {
namespace gd = Gdiplus;
struct Spoken final : Sound {
    string bytes;
    Spoken(fs::path dir) : bytes(readFile(dir / L"line.f32")) {
        if (bytes.size() != 16 * rate * 4)
            throw std::runtime_error("Run speech.ps1 first");
    }
    void read(Tick at, std::span<float> dest) override {
        Tick n = (at * rate + second / 2) / second;
        if (n < 0 || n + Tick(dest.size()) > 16 * rate)
            throw std::runtime_error("unexpected audio range");
        memcpy(dest.data(), bytes.data() + n * 4, dest.size() * 4);
    }
};
inline void fixture(Surface& bg, int f, int fps, bool cue) {
    gd::Graphics g(bg.dc);
    g.SetSmoothingMode(gd::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(gd::TextRenderingHintAntiAliasGridFit);
    g.ScaleTransform(bg.w / 960.f, bg.h / 540.f);
    g.Clear(0xff191a1f);
    gd::SolidBrush tile(0xff292b32), rail(0xff3e414c), mint(0xff71e1c1), hot(0xffff7256), flash(0xfff4e1ab);
    rounded(g, hot, 58, 44, 29, 29, 9);
    label(g, L"随讲", 100, 31, 90, 54, 24, 0xfff7f8fb, true, false);
    label(g, L"CueFrame    /    SYNC TEST", 166, 32, 460, 54, 16, 0xffa7a9b3, false, false, L"Segoe UI");
    for (int i = 0; i < 3; ++i) {
        int y = 126 + i * 109;
        rounded(g, tile, 58, float(y), 844, 88, 18);
        rounded(g, rail, 84, float(y + 19), 52, 50, 12);
        wchar_t letter[2] = {wchar_t('A' + i)};
        label(g, letter, 84, y + 19, 52, 50, 24, 0xfff4f5f9, true, true, L"Segoe UI");
        label(g, std::array{L"云杉", L"暮光", L"珊瑚"}[i], 163, y + 18, 140, 52, 24, 0xffefeff4, false, false);
        rounded(g, rail, 330, float(y + 41), 508, 6, 3);
        float amount = .57f + .28f * sinf(i * 1.6f + 1.6f * f / fps);
        rounded(g, i == 2 ? hot : mint, 330, float(y + 41), 508 * amount, 6, 3);
        g.FillEllipse(&flash, int(330 + 508 * amount) - 8, y + 36, 16, 16);
    }
    wchar_t tick[60];
    swprintf_s(tick, L"FRAME   %04d", f);
    label(g, tick, 62, 454, 350, 52, 18, 0xffb9bdc5, false, false, L"Consolas");
    if (cue)
        g.FillRectangle(&flash, 830, 450, 72, 60);
}
inline json verifyTimeline(const fs::path& dir, int fps, bool allow, int w) {
    Spoken audio(dir);
    int row = readJson(dir / L"challenge.json").at("row");
    int y = 170 + row * 109;
    Settings s;
    s.fps = fps;
    s.maxEdge = 0;
    s.gain = 12;
    auto file = dir / (wide(token()) + L".mp4");
    Tick mark = now();
    Report report;
    Monitor meter;
    Timeline stream(s, file, w, w * 9 / 16, &audio, nullptr, report, meter, allow);
    Ink ink;
    Surface bg(w, w * 9 / 16);
    float sc = w / 960.f;
    ink.dpi = sc * 1.5f;
    auto point = [sc](float x, float y) { return POINT{long(x * sc), long(y * sc)}; };
    // 0..3 live, 3..7 frozen (ink is live), 7..10 pause, 10..15 resume.
    int pulses = 0;
    for (int f = 0; f < 15 * fps; f++) {
        double t = double(f) / fps;
        if (t >= 7 && t < 10)
            continue;
        bool flash = (t >= 2.88 && t < 2.98) || (t >= 6.85 && t < 6.95) || (t >= 14.48 && t < 14.58);
        if (t <= 3 || t >= 10)
            fixture(bg, f, fps, flash);
        if (t >= 3 && t < 7) {
            gd::Graphics g(bg.dc);
            gd::SolidBrush b(flash ? 0xfff4e1ab : 0xff191a1f);
            g.FillRectangle(&b, int(830 * sc), int(450 * sc), int(72 * sc), int(60 * sc));
        }
        Tick tick = f * second / fps;
        if (t < 3)
            ink.mouse = point(640 + 120 * sinf(float(t) * 1.6f), 170);
        else if (t < 3.8)
            ink.mouse = point(300, float(y));
        else if (t < 5.1) {
            float a = float((t - 3.8) * 5.2);
            auto p = point(167 + 106 * cosf(a), y + 40 * sinf(a));
            if (!ink.pressing) {
                ink.active = Tool::pen;
                ink.begin(p, 0xff674a);
            } else
                ink.move(p);
        } else if (t < 5.4)
            ink.end(tick);
        else if (t < 6.1) {
            if (!ink.pressing) {
                ink.active = Tool::arrow;
                ink.begin(point(410, y - 52), 0xffcc45);
            }
            ink.move(point(410 - 177 * float(t - 5.4), float(y - 52 + 69 * (t - 5.4))));
        } else if (t < 7)
            ink.end(tick);
        else {
            ink.active = Tool::pointer;
            ink.strokes.clear();
            ink.mouse = point(766, 383);
        }
        stream.write(tick, bg, ink);
        ++pulses;
    }
    stream.finish();
    report.file = file;
    if (pulses != 12 * fps || report.frames != pulses || !report.heard || report.duration != 12 * second)
        throw std::runtime_error("time range or audio mismatch");
    auto j = report.describe();
    j["fps"] = fps;
    j["allowHardware"] = allow;
    j["wallSeconds"] = (now() - mark) / double(second);
    j["bytes"] = fs::file_size(file);
    return j;
}
} // namespace cf

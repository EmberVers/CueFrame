#pragma once
#include "recorder.h"

namespace cf {
inline void checkInk() {
    auto expect = [](bool ok, const char* message) {
        if (!ok)
            throw std::runtime_error(message);
    };
    Ink ink;
    ink.active = Tool::pen;
    ink.brush.seconds = 0;
    auto draw = [&](const vector<POINT>& path, Tick end = second) {
        ink.begin(path.front(), 0x549bff);
        for (size_t i = 1; i < path.size(); ++i)
            ink.move(path[i]);
        expect(!ink.strokes.empty() && ink.strokes.back().tool == Tool::pen &&
                   ink.strokes.back().points.size() == path.size(),
               "gesture changed the freehand trace before release");
        ink.end(end);
        return ink.strokes.back().tool;
    };
    const vector<POINT> line{{15, 94}, {43, 85}, {82, 78}, {116, 66}, {150, 60}, {190, 48}};
    auto originalLine = [&]() {
        if (ink.strokes.empty() || ink.strokes.back().tool != Tool::pen)
            return false;
        const auto& points = ink.strokes.back().points;
        return std::equal(points.begin(), points.end(), line.begin(), line.end(),
                          [](POINT a, POINT b) { return a.x == b.x && a.y == b.y; });
    };
    ink.brush.gestures = false;
    draw(line);
    expect(originalLine(), "gesture switch off changed the original trace");
    ink.brush.gestures = true;
    expect(draw(line) == Tool::line, "slightly uneven line not recognized");
    ink.undo();
    expect(ink.strokes.size() == 2 && originalLine(), "first undo did not restore the exact raw trace");
    ink.undo();
    expect(ink.strokes.size() == 1 && originalLine(), "second undo removed an earlier mark");
    ink.redo();
    expect(ink.strokes.size() == 2 && originalLine(), "redo skipped the freehand step");
    ink.redo();
    expect(ink.strokes.size() == 2 && ink.strokes.back().tool == Tool::line && !ink.canRedo(),
           "redo did not restore the recognized shape");
    ink.undo();
    expect(draw({{25, 169}, {71, 131}, {108, 104}, {146, 72}, {184, 43}, {181, 64}}) == Tool::arrow,
           "short hook at the end of a shaft did not form an arrow");
    expect(!ink.canRedo(), "a new stroke kept a stale redo branch");
    expect(draw({{36, 24}, {104, 21}, {191, 24}, {189, 64}, {192, 112}, {124, 114}, {33, 110}, {35, 65}, {34, 32}}) ==
               Tool::box,
           "rough rectangle with a small gap not recognized");
    expect(draw({{111, 23},
                 {149, 28},
                 {176, 44},
                 {189, 65},
                 {181, 88},
                 {153, 105},
                 {111, 112},
                 {72, 108},
                 {43, 89},
                 {32, 67},
                 {42, 45},
                 {68, 30},
                 {101, 24}}) == Tool::ellipse,
           "rough ellipse with a small gap not recognized");
    expect(draw({{20, 28}, {67, 140}, {98, 37}, {40, 94}, {149, 114}, {120, 25}, {170, 67}}) == Tool::pen,
           "unstructured scribble forced into a shape");

    ink.clear();
    ink.brush.width = 8;
    ink.brush.opacity = 40;
    ink.brush.seconds = 3;
    draw(line, 2 * second);
    ink.brush.width = 4;
    ink.brush.opacity = 100;
    ink.brush.seconds = 0;
    draw({{35, 55}}, 3 * second);
    ink.prune(5 * second - 1);
    expect(ink.strokes.size() == 2 && ink.strokes[0].size == 8 && ink.strokes[0].opacity == 40 &&
               ink.strokes[0].seconds == 3 && ink.strokes[0].ended == 2 * second && ink.strokes[1].size == 4 &&
               ink.strokes[1].opacity == 100 && !ink.strokes[1].seconds,
           "changing brush settings restyled or prematurely expired a prior stroke");
    ink.prune(5 * second + 1);
    expect(ink.strokes.size() == 1 && ink.strokes.front().points.size() == 1, "expired the wrong mark");
    ink.brush.seconds = 1;
    draw(line, 6 * second);
    ink.undo();
    ink.undo();
    ink.prune(8 * second);
    ink.redo();
    ink.redo();
    expect(ink.strokes.size() == 1 && ink.strokes.front().points.size() == 1 && !ink.canRedo(),
           "redo resurrected expired ink or lost the permanent mark");
    ink.clear();
    expect(draw({{0, 0}, {400, 0}, {1000, 0}, {978, 16}}, 9 * second) == Tool::arrow,
           "a small return hook on a long arrow was lost");
    ink.clear();
    ink.undo();
    ink.delay(2 * second);
    ink.prune(11 * second);
    expect(ink.canRedo() && ink.strokes.size() == 1, "pause consumed the lifetime of a restored stroke");
    ink.prune(12 * second);
    expect(!ink.canRedo() && ink.strokes.empty(), "expired clear still enabled redo");
}

inline string checkInkMovie(const fs::path& dir) {
    Settings settings;
    settings.fps = 30;
    settings.cursor = settings.mic = settings.system = false;
    Report report;
    Monitor meter;
    Surface base(512, 192);
    std::fill_n(base.pixels, size_t(base.w) * base.h, 0xff202020);
    const auto file = dir / (wide(token()) + L".mp4");
    Timeline stream(settings, file, base.w, base.h, nullptr, nullptr, report, meter, false);
    Ink ink;
    ink.active = Tool::pen;
    ink.brush = {true, 18, 40, 1};
    ink.begin({48, 56}, 0xffffff);
    ink.move({240, 64});
    ink.move({464, 56});
    ink.end(second);
    ink.brush = {true, 4, 100, 0};
    ink.begin({48, 136}, 0xffffff);
    ink.move({255, 129});
    ink.move({464, 136});
    ink.end(second);
    for (int i = 0; i < 45; ++i) {
        Tick t = second + second * i / settings.fps;
        ink.prune(t);
        stream.write(t, base, ink);
    }
    stream.finish();
    return utf8(file.wstring());
}
} // namespace cf

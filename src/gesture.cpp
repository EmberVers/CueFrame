#include "surface.h"

namespace cf {
namespace {
double distance(POINT a, POINT b) {
    return std::hypot(double(b.x - a.x), double(b.y - a.y));
}

// Use the length of each segment as its weight. Lingering at a corner must
// not bias the result, and a fast sweep may contain just a few events.
bool straight(std::span<const POINT> path, double dpi) {
    const POINT a = path.front(), b = path.back();
    const double span = distance(a, b);
    if (span < 16 * dpi)
        return false;
    double backtrack = 0, previous = 0;
    for (auto p : path) {
        double x = p.x - a.x, y = p.y - a.y;
        double across = std::abs(x * (b.y - a.y) - y * (b.x - a.x)) / span;
        if (across > max(3.0 * dpi, span * .083))
            return false;
        double along = (x * (b.x - a.x) + y * (b.y - a.y)) / span;
        backtrack += max(0., previous - along);
        previous = along;
    }
    return backtrack < span * .16;
}

bool arrow(std::span<const POINT> path, size_t tip, double dpi) {
    if (!tip || tip + 1 >= path.size())
        return false;
    POINT a = path.front(), b = path[tip];
    const double length = distance(a, b);
    if (length < 23 * dpi || !straight(path.first(tip + 1), dpi))
        return false;
    double reach = 0, tail = 0;
    bool hook = false;
    for (size_t i = tip + 1; i < path.size(); ++i) {
        auto p = path[i];
        double r = distance(p, b);
        reach = max(reach, r);
        tail += distance(path[i - 1], p);
        // A single return hook or both wings drawn without lifting the pen.
        double back = ((b.x - p.x) * double(b.x - a.x) + (b.y - p.y) * double(b.y - a.y)) / length;
        if (r >= clamp(length * .04, 5. * dpi, 14. * dpi) && back > .26 * r && back < .985 * r)
            hook = true;
    }
    return hook && reach < length * .52 && tail < length * 1.45;
}

Tool loop(std::span<const POINT> path, POINT lo, POINT hi, double dpi) {
    double w = hi.x - lo.x, h = hi.y - lo.y;
    if (min(w, h) < 12 * dpi || path.size() < 5)
        return Tool::pen;
    auto norm = [&](POINT p) { return std::pair{2.0 * (p.x - lo.x) / w - 1, 2.0 * (p.y - lo.y) / h - 1}; };
    const auto [startX, startY] = norm(path.front());
    const auto [endX, endY] = norm(path.back());
    if (std::hypot(startX - endX, startY - endY) > .72)
        return Tool::pen;
    double perimeter = 0, twiceArea = 0, boxError = 0, ellipseError = 0;
    for (size_t i = 0; i < path.size(); ++i) {
        auto [x, y] = norm(path[i]);
        auto [u, v] = norm(path[(i + 1) % path.size()]);
        const double length = std::hypot(u - x, v - y);
        perimeter += length;
        twiceArea += x * v - y * u;
        // Include interpolated points so a sparse rectangle still has edges.
        const int n = max(1, int(std::ceil(length * 10)));
        for (int j = 0; j < n; ++j) {
            const double k = (j + .5) / n;
            const double px = x + k * (u - x), py = y + k * (v - y);
            boxError += (1 - max(std::abs(px), std::abs(py))) * length / n;
            ellipseError += std::abs(1 - std::hypot(px, py)) * length / n;
        }
    }
    // Self crossings and repeated passes have too little signed area for the distance travelled.
    double fill = std::abs(twiceArea) / 8;
    if (fill < .56 || perimeter > 10.4 || fill * 12 < perimeter)
        return Tool::pen;
    if (boxError < .14 * perimeter && boxError < ellipseError && fill > .78)
        return Tool::box;
    if (ellipseError < .16 * perimeter)
        return Tool::ellipse;
    return Tool::pen;
}
} // namespace

std::optional<Stroke> recognize(const Stroke& s, float dpi) {
    const auto& path = s.points;
    if (path.size() < 2)
        return {};
    auto shape = [&](Tool kind, POINT a, POINT b) {
        return Stroke{kind, s.color, s.size, {a, b}, s.ended, s.opacity, s.seconds};
    };
    POINT lo = path.front(), hi = lo;
    size_t tip = 0;
    double farthest = 0;
    for (size_t i = 1; i < path.size(); ++i) {
        POINT p = path[i];
        lo = {min(p.x, lo.x), min(p.y, lo.y)};
        hi = {max(p.x, hi.x), max(p.y, hi.y)};
        const double d = distance(path.front(), p);
        if (d > farthest) {
            farthest = d;
            tip = i;
        }
    }
    if (auto kind = loop(path, lo, hi, dpi); kind != Tool::pen)
        return shape(kind, lo, hi);
    if (arrow(path, tip, dpi))
        return shape(Tool::arrow, path.front(), path[tip]);
    if (path.size() > 2 && straight(path, dpi))
        return shape(Tool::line, path.front(), path.back());
    return {};
}
} // namespace cf

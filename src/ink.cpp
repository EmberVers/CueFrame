#include "surface.h"

namespace cf {
Ink Ink::snapshot() const {
    // The UI owns the history. Never copy hidden strokes into the frame loop.
    Ink out;
    out.strokes = strokes;
    out.mouse = mouse;
    out.active = active;
    out.clicked = clicked;
    out.dpi = dpi;
    return out;
}

void Ink::remember(Step step) {
    past.push_back(std::move(step));
    // One gesture has at most two steps. Bound retained points even after clears.
    while (past.size() > 1000)
        past.pop_front();
}

void Ink::begin(POINT p, uint32_t color) {
    if (active == Tool::pointer || active == Tool::lens || pressing)
        return;
    future.clear();
    if (strokes.size() >= 500) {
        strokes.erase(strokes.begin());
        // Drop the oldest visible mark and any history preceding it.
        auto first = std::find_if(past.rbegin(), past.rend(), [](const Step& e) { return e.edit == Edit::clear; });
        past.erase(past.begin(), first.base());
        if (!past.empty() && past.front().edit == Edit::add)
            past.pop_front();
        if (!past.empty() && past.front().edit == Edit::shape)
            past.pop_front();
    }
    strokes.push_back({active, color, brush.width * dpi, {p}, 0, brush.opacity, brush.seconds});
    pressing = true;
    mouse = p;
}

void Ink::move(POINT p) {
    mouse = p;
    if (!pressing || strokes.empty())
        return;
    auto& s = strokes.back();
    auto& v = s.points;
    if (s.tool != Tool::pen && v.size() > 1)
        v.back() = p;
    else if ((v.back().x != p.x || v.back().y != p.y) && v.size() < 20000)
        v.push_back(p);
}

void Ink::end(Tick t) {
    if (!std::exchange(pressing, false) || strokes.empty())
        return;
    auto& s = strokes.back();
    s.ended = t;
    timed |= s.seconds != 0;
    remember({Edit::add, s.expiry(), {}});
    if (s.tool == Tool::pen && brush.gestures) {
        if (auto shape = recognize(s, dpi)) {
            Step step{Edit::shape, s.expiry(), {}};
            step.saved.push_back(std::move(s));
            s = std::move(*shape);
            remember(std::move(step));
        }
    }
}

void Ink::undo() {
    if (past.empty() || pressing)
        return;
    auto& step = past.back();
    if (step.edit == Edit::clear)
        strokes.swap(step.saved);
    else if (!strokes.empty()) {
        if (step.edit == Edit::shape)
            std::swap(strokes.back(), step.saved.front());
        else {
            step.saved.push_back(std::move(strokes.back()));
            strokes.pop_back();
        }
    }
    future.push_back(std::move(step));
    past.pop_back();
}

void Ink::redo() {
    if (future.empty() || pressing)
        return;
    auto& step = future.back();
    if (step.edit == Edit::clear)
        strokes.swap(step.saved);
    else if (step.edit == Edit::shape)
        std::swap(strokes.back(), step.saved.front());
    else {
        strokes.push_back(std::move(step.saved.front()));
        step.saved.clear();
    }
    remember(std::move(step));
    future.pop_back();
}

void Ink::clear() {
    if (strokes.empty() || pressing)
        return;
    future.clear();
    // When clear is undone, saved is empty. Expire the redo with its last mark.
    Tick until = 0;
    for (const auto& s : strokes) {
        if (!s.expiry()) {
            until = 0;
            break;
        }
        until = max(until, s.expiry());
    }
    remember({Edit::clear, until, std::exchange(strokes, {})});
}

bool Ink::prune(Tick t) {
    if (!timed)
        return false;
    timed = false;
    auto expired = [&](const Stroke& s) {
        if (s.expiry() && t >= s.expiry())
            return true;
        timed |= s.seconds != 0;
        return false;
    };
    const auto count = strokes.size();
    std::erase_if(strokes, expired);
    for (auto* history : {&past, &future}) {
        for (auto& step : *history)
            if (step.edit == Edit::clear)
                std::erase_if(step.saved, expired);
        std::erase_if(*history, [&](const Step& step) {
            if (step.expires && t >= step.expires)
                return true;
            timed |= step.expires != 0;
            return false;
        });
    }
    return count != strokes.size() || std::any_of(strokes.begin(), strokes.end(), [t](const Stroke& s) {
               return s.expiry() && s.expiry() - t <= second;
           });
}

void Ink::each(const std::function<void(Stroke&)>& visit) {
    for (auto& s : strokes)
        visit(s);
    for (auto* stack : {&past, &future})
        for (auto& step : *stack)
            for (auto& s : step.saved)
                visit(s);
}

void Ink::delay(Tick delta) {
    if (!timed)
        return;
    each([delta](Stroke& s) {
        if (s.expiry())
            s.ended += delta;
    });
    for (auto* stack : {&past, &future})
        for (auto& step : *stack)
            if (step.expires)
                step.expires += delta;
}

void Ink::transform(const std::function<void(POINT&)>& adjust) {
    each([&](Stroke& s) {
        for (auto& p : s.points)
            adjust(p);
    });
}
} // namespace cf

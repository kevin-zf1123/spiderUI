#include "window_controls.hpp"
#include <algorithm>
#include <cmath>

namespace spiderui::detail {
namespace {
using Part = WindowControls::Part;
constexpr Part mac[] = {Part::Close, Part::Minimize, Part::Zoom, Part::Move};
constexpr Part other[] = {Part::Move, Part::Minimize, Part::Zoom, Part::Close};
constexpr float margin = 8, pitch = 24;
}  // namespace
Rect WindowControls::bounds(Rect view) const {
    constexpr float width = 4 * pitch + 8;
    return {left_ ? margin : view.w - margin - width, margin, width, 32};
}
WindowControls::Part WindowControls::hit(Rect view, Point at) const {
    const auto box = bounds(view);
    if (!box.contains(at))
        return Part::Outside;
    return (left_ ? mac : other)[std::clamp(int((at.x - box.x - 4) / pitch), 0, 3)];
}
SDL_HitTestResult WindowControls::edge(Rect view, Point at, bool zoomed) const {
    if (!view.contains(at))
        return SDL_HITTEST_NORMAL;
    if (!zoomed) {
        const bool l = at.x < 5, r = at.x >= view.w - 5;
        const bool t = at.y < 5, b = at.y >= view.h - 5;
        if (t || b || l || r) {
            if (at.y < 11 && at.x < 11)
                return SDL_HITTEST_RESIZE_TOPLEFT;
            if (at.y < 11 && at.x >= view.w - 11)
                return SDL_HITTEST_RESIZE_TOPRIGHT;
            if (at.y >= view.h - 11 && at.x < 11)
                return SDL_HITTEST_RESIZE_BOTTOMLEFT;
            if (at.y >= view.h - 11 && at.x >= view.w - 11)
                return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
            if (l)
                return SDL_HITTEST_RESIZE_LEFT;
            if (r)
                return SDL_HITTEST_RESIZE_RIGHT;
            return t ? SDL_HITTEST_RESIZE_TOP : SDL_HITTEST_RESIZE_BOTTOM;
        }
    }
    if (visible() && hit(view, at) == Part::Move)
        return SDL_HITTEST_DRAGGABLE;
    // A narrow central grab area also works without summoning the buttons.
    if (std::abs(at.x - view.w / 2) < 72 && at.y < 9)
        return SDL_HITTEST_DRAGGABLE;
    return SDL_HITTEST_NORMAL;
}
WindowControls::Response WindowControls::input(Rect view, const Event& e, bool busy) {
    Response r;
    if (e.type == Input::WindowBlur || e.type == Input::Cancel || busy) {
        r.changed = visible();
        over_ = held_ = Part::Outside;
        return r;
    }
    if (e.surface || (e.type != Input::Move && e.type != Input::Down && e.type != Input::Up))
        return r;
    if (held() && (e.device != device_ || e.pointer != pointer_))
        return r;
    const auto at = e.position;
    // Approaching from above or from the outer edge reveals the controls.
    // A direct click inside the workspace never invokes a hidden action.
    const float x = left_ ? at.x : view.w - at.x;
    const bool near = view.contains(at) && x < 118 && at.y < 44 && (x < 10 || at.y < 11);
    const bool shown = visible();
    const auto part = hit(view, at);
    Part next = Part::Outside;
    if ((shown && bounds(view).inset(-8).contains(at)) || (near && !e.buttons))
        next = part == Part::Outside ? Part::Surround : part;
    r.changed = next != over_;
    over_ = next;
    if (e.type == Input::Down && (e.button <= 1) && (shown || near) && (near || part != Part::Outside)) {
        pointer_ = e.pointer;
        device_ = e.device;
        held_ = shown && part != Part::Outside ? part : Part::Surround;
        r.changed = true;
    }
    r.consumed = held() || (shown && part != Part::Outside && e.type == Input::Move);
    if (held() && e.type == Input::Up) {
        if (e.button <= 1 && part == held_)
            r.activate = part;
        held_ = Part::Outside;
        if (r.activate != Part::Outside || !view.contains(at))
            over_ = Part::Outside;
        else if (near)
            over_ = Part::Surround;
        r.changed = true;
    }
    return r;
}
void WindowControls::paint(Frame& frame, Theme theme, bool zoomed) const {
    if (!visible())
        return;
    const auto box = bounds(frame.viewport);
    const auto c = palette(theme);
    Painter p(frame, frame.viewport);
    Glass rim;
    rim.bevel = 6;
    rim.thickness = 9;
    rim.frost = 2;
    rim.highlight = .8f;
    auto tint = c.panel;
    tint.a = theme == Theme::Light ? .48f : .6f;
    p.box({box.x, box.y + 1.5f, box.w, box.h}, Color::rgb(0x000000, .14f), 16);
    p.glass(box, tint, 16, rim);
    rim.bevel = 3;
    rim.frost = 0;
    rim.thickness = 4;
    for (int i = 0; i < 4; ++i) {
        const auto action = (left_ ? mac : other)[i];
        const auto x = box.x + 4 + pitch * (i + .5f), y = box.y + box.h / 2;
        if (action == Part::Move) {
            for (int dy : {-4, 0, 4})
                for (int dx : {-2, 2})
                    p.box({x + dx - 1, y + dy - 1, 2, 2}, c.secondary, 1);
            continue;
        }
        const float radius = action == held_ ? 7.5f : action == over_ ? 10.f : 8.5f;
        const auto hue = action == Part::Close ? 0xff5449 : action == Part::Minimize ? 0xffbd21 : 0x2bc755;
        const Rect bead{x - radius, y - radius, 2 * radius, 2 * radius};
        auto shade = bead;
        shade.y += .8f;
        p.box(shade, Color::rgb(0x121921, .28f), radius);
        p.glass(bead, Color::rgb(hue, action == held_ ? .94f : .78f), radius, rim);
        // A coloured glass button must keep its shape over both white
        // paper and the dark surrounds. Catch light on its upper rim.
        p.box(bead.inset(.35f), {0, 0, 0, 0}, radius, Color::rgb(0xffffff, .26f), .7f);
        const auto gleam = Color::rgb(0xffffff, action == held_ ? .27f : .65f);
        auto point = [&](float u, float v) { return Point{x + u * radius, y + v * radius}; };
        p.line(point(-.65f, -.43f), point(-.43f, -.65f), gleam, .9f);
        p.line(point(-.43f, -.65f), point(-.13f, -.76f), gleam, .9f);
        p.line(point(.17f, .75f), point(.44f, .64f), Color::rgb(0xffffff, .35f), .75f);
        const auto ink = Color::rgb(0x141820, action == over_ ? .94f : .72f);
        auto line = [&](float a, float b, float u, float v) { p.line({x + a, y + b}, {x + u, y + v}, ink, 1.45f); };
        if (action == Part::Close) {
            line(-3, -3, 3, 3);
            line(-3, 3, 3, -3);
        } else if (action == Part::Minimize) {
            line(-4, 0, 4, 0);
        } else if (zoomed) {
            line(-.8f, -4, -.8f, -.8f);
            line(-4, -.8f, -.8f, -.8f);
            line(.8f, 4, .8f, .8f);
            line(4, .8f, .8f, .8f);
        } else {
            line(-3.5f, -3.5f, 0, -3.5f);
            line(-3.5f, 0, -3.5f, -3.5f);
            line(3.5f, 3.5f, 0, 3.5f);
            line(3.5f, 0, 3.5f, 3.5f);
        }
    }
}
}  // namespace spiderui::detail

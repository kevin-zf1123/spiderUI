#include "window_controls.hpp"
#include <algorithm>
#include <cmath>
#include <array>

namespace spiderui::detail {
namespace {
constexpr float margin = 8, pitch = 24;

void caption(Frame& frame, Rect box, std::string_view text, Color base, Theme theme) {
    if (box.w < 52 || text.empty())
        return;
    const auto maximum = box.w;
    float width = 30;
    for (unsigned char c : text)
        if ((c & 0xc0) != 0x80)
            width += c == ' ' ? 4.3f : c < 128 ? 8.f : 13.5f;
    box.w = std::min(maximum, width);
    box.x += (maximum - box.w) * .5f;
    Painter p(frame, frame.viewport);
    if (frame.panel_glass)
        p.capsule(box, base);
    else {
        base.a = .16f;
        p.glass(box, base, box.h * .5f, Glass{});
    }
    p.text({box.x + 10, box.y, box.w - 20, box.h}, text, caption_ink(theme), 13, Align::Center);
}
}  // namespace
WindowControls::Part WindowControls::at(int index) const {
    constexpr Part mac[] = {Part::Close, Part::Minimize, Part::Zoom};
    constexpr Part right[] = {Part::Minimize, Part::Zoom, Part::Close};
    if (layout_ == Layout::Windows)
        return mac[2 - index];
    return layout_ == Layout::Mac ? mac[index] : right[index];
}
Rect WindowControls::bounds(Rect view) const {
    constexpr float width = 3 * pitch + 8;
    return {view.x + (layout_ == Layout::Mac ? margin : view.w - margin - width), view.y + 4, width, 28};
}
Rect WindowControls::grip(Rect view) const {
    const float gap = bounds(view).w + margin;
    return {view.x + (layout_ == Layout::Mac ? gap : 5.f), view.y + 5,
            std::max(0.f, view.w - gap - 5), grip_bottom - 5};
}
WindowControls::Part WindowControls::hit(Rect view, Point at) const {
    const auto box = bounds(view);
    if (!box.contains(at))
        return Part::Outside;
    return this->at(std::clamp(int((at.x - box.x - 4) / pitch), 0, 2));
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
    if (grip(view).contains(at))
        return SDL_HITTEST_DRAGGABLE;
    return SDL_HITTEST_NORMAL;
}
bool WindowControls::compositor_press(Rect view, Point at, std::uint64_t time) {
    const auto previous = compositor_time_;
    compositor_time_ = 0;
    if (!grip(view).contains(at))
        return false;
    const TapOptions tap;
    if (previous && time >= previous && time - previous <= std::uint64_t(tap.duration.count()) * 1000000 &&
        std::hypot(at.x - compositor_down_.x, at.y - compositor_down_.y) <= tap.travel)
        return true;
    compositor_time_ = time;
    compositor_down_ = at;
    return false;
}
WindowControls::Response WindowControls::input(Rect view, const Event& e, bool busy, bool fullscreen) {
    Response r;
    if (e.type == Input::WindowBlur || e.type == Input::Cancel || busy) {
        r.changed = over_ != Part::Outside || held();
        over_ = held_ = Part::Outside;
        compositor_time_ = 0;
        return r;
    }
    if (e.surface || (e.type != Input::Move && e.type != Input::Down && e.type != Input::Up))
        return r;
    if (held() && (e.device != device_ || e.pointer != pointer_))
        return r;
    const auto at = e.position;
    if (gripping()) {
        r.consumed = true;
        if (std::hypot(at.x - down_.x, at.y - down_.y) > drag_threshold(e.device))
            double_click_ = false;
        if (e.type == Input::Up) {
            if (double_click_ && grip(view).contains(at))
                r.activate = Part::Zoom;
            held_ = Part::Outside;
            r.changed = true;
        }
        return r;
    }
    if (!fullscreen && e.type == Input::Down && e.button <= 1 && grip(view).contains(at)) {
        pointer_ = e.pointer;
        device_ = e.device;
        down_ = at;
        double_click_ = e.clicks == 2;
        held_ = Part::Grip;
        over_ = Part::Outside;
        r.consumed = r.changed = true;
        return r;
    }
    const auto part = hit(view, at);
    r.changed = part != over_;
    over_ = part;
    if (e.type == Input::Down && e.button <= 1 && part != Part::Outside) {
        pointer_ = e.pointer;
        device_ = e.device;
        option_ = (e.modifiers & Alt) != 0;
        held_ = part;
        r.changed = true;
    }
    r.consumed = held() || (part != Part::Outside && e.type == Input::Move) ||
                 (fullscreen && grip(view).contains(at));
    if (held() && e.type == Input::Up) {
        if (e.button <= 1 && part == held_)
            r.activate = part == Part::Zoom && !option_ ? Part::Fullscreen : part;
        held_ = Part::Outside;
        r.changed = true;
    }
    return r;
}
void WindowControls::paint(Frame& frame, Theme theme, bool zoomed, bool fullscreen, std::string_view title) const {
    const auto c = palette(theme);
    const auto view = frame.viewport;
    const auto pad = bounds(view).w + margin + 7;
    caption(frame, {view.x + pad, view.y + 4, view.w - 2 * pad, 28}, title, c.background, theme);
    Painter p(frame, frame.viewport);
    const auto box = bounds(frame.viewport);
    Glass rim;
    rim.bevel = 6;
    rim.thickness = 9;
    rim.frost = 2;
    rim.highlight = .8f;
    auto tint = c.panel;
    tint.a = theme == Theme::Light ? .48f : .6f;
    p.box({box.x, box.y + 1.5f, box.w, box.h}, Color::rgb(0x000000, .14f), 16);
    if (frame.panel_glass)
        p.capsule(box, tint);
    else
        p.glass(box, tint, 16, rim);
    rim.bevel = 3;
    rim.frost = 0;
    rim.thickness = 4;
    for (int i = 0; i < 3; ++i) {
        const auto action = at(i);
        const auto x = box.x + 4 + pitch * (i + .5f), y = box.y + box.h / 2;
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
        } else if (zoomed || fullscreen) {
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

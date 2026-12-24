#include "window_controls.hpp"
#include <algorithm>
#include <cmath>
#include <array>

namespace spiderui::detail {
namespace {
constexpr float margin = 8, pitch = 24;

Color sample(Color base, const Draw& draw, Point at) {
    if (!draw.clip.contains(at))
        return base;
    auto color = draw.fill;
    if (draw.kind == Primitive::Image && draw.image) {
        const auto& im = *draw.image;
        const auto& m = draw.transform;
        const double determinant = double(m.x.x) * m.y.y - double(m.y.x) * m.x.y;
        if (!std::isfinite(determinant) || !determinant || !im.width || !im.height || draw.rect.empty())
            return base;
        const auto p = m.unmap(at);
        const auto r = draw.rect;
        if (!r.contains(p))
            return base;
        auto index = [](float u, std::uint32_t n) {
            return std::min(std::size_t(std::clamp(double(u), 0., 1.) * n), std::size_t(n - 1));
        };
        const auto x = index((p.x - r.x) / r.w, im.width);
        const auto y = index((p.y - r.y) / r.h, im.height);
        const auto i = std::uint64_t(y) * im.width + x;
        if (i >= im.rgba.size() / 4)
            return base;
        const auto* pixel = im.rgba.data() + 4 * i;
        color = {pixel[0] * color.r / 255, pixel[1] * color.g / 255,
                 pixel[2] * color.b / 255, pixel[3] * color.a / 255};
    } else if ((draw.kind != Primitive::Box && draw.kind != Primitive::Glass) || !draw.rect.contains(at))
        return base;
    return {std::lerp(base.r, color.r, color.a), std::lerp(base.g, color.g, color.a),
            std::lerp(base.b, color.b, color.a), 1};
}
float luminance(Color c) {
    auto linear = [](float x) { return x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f); };
    return .2126f * linear(c.r) + .7152f * linear(c.g) + .0722f * linear(c.b);
}
// Sample the already prepared artwork in window space. No GPU readback or
// extra canvas raster is needed when the user moves the paper under the title.
void caption(Frame& frame, Rect box, std::string_view text, Color base) {
    if (box.w < 52 || text.empty())
        return;
    const auto maximum = box.w;
    float width = 30;
    for (unsigned char c : text)
        if ((c & 0xc0) != 0x80)
            width += c == ' ' ? 4.3f : c < 128 ? 8.f : 13.5f;
    box.w = std::min(maximum, width);
    box.x += (maximum - box.w) * .5f;
    constexpr int nx = 19, ny = 3;
    std::array<Color, nx * ny> colors;
    colors.fill(base);
    for (const auto& draw : frame.draws) {
        if (draw.clip.clipped(box).empty())
            continue;
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) {
                auto& pixel = colors[x + y * nx];
                pixel = sample(pixel, draw, {box.x + box.w * (x + .5f) / nx, box.y + box.h * (y + .5f) / ny});
            }
    }
    float low = 1, high = 0, sum = 0;
    for (auto color : colors) {
        const auto l = luminance(color);
        sum += l;
        low = std::min(low, l);
        high = std::max(high, l);
    }
    // Compare black/white contrast in linear sRGB. Stronger tint separates
    // the foreground from a photograph or an edge crossing the caption.
    const float mean = sum / colors.size();
    const bool light = (mean + .05f) * (mean + .05f) >= .0525f;
    const bool mixed = light ? low < .175f : high > .1833f;
    auto ink = Color::rgb(light ? 0 : 0xffffff);
    auto tint = Color::rgb(light ? 0xffffff : 0, mixed ? (light ? .54f : .62f) : .18f);
    Glass lens;
    lens.bevel = 3;
    lens.thickness = 5;
    lens.frost = 3;
    lens.highlight = .48f;
    Painter p(frame, frame.viewport);
    p.glass(box, tint, box.h * .5f, lens);
    p.text({box.x + 10, box.y, box.w - 20, box.h}, text, ink, 13, Align::Center);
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
    caption(frame, {view.x + pad, view.y + 4, view.w - 2 * pad, 28}, title, c.background);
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

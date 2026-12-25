#include <spiderui/window.hpp>
#include <spiderui/ui.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <limits>
#include <stdexcept>

namespace spiderui {
Rect Desktop::reachable(Rect b) const {
    if (work_areas.empty() || b.empty())
        return b;
    auto best=work_areas.front();
    float largest=-1;
    const Rect title{b.x,b.y,b.w,std::min(28.f,b.h)};
    for(auto work:work_areas) {
        auto part=title.clipped(work);
        if (!part.empty() && part.h==title.h && part.w>=std::min(title.w,76.f) &&
            b.w <= work.w && b.h <= work.h)
            return b;
        float area=part.empty()?0:part.w*part.h;
        if (area>largest) {
            best=work;
            largest=area;
        }
    }
    b.w=std::min(b.w,best.w);
    b.h=std::min(b.h,best.h);
    b.x=std::clamp(b.x,best.x,best.x+(best.w-b.w));
    b.y=std::clamp(b.y,best.y,best.y+(best.h-b.h));
    return b;
}
bool Rect::empty() const {
    return !(w > 0 && h > 0);
}
bool Rect::contains(Point p) const {
    return p.x >= x && p.y >= y && p.x < x + w && p.y < y + h;
}
Rect Rect::clipped(Rect b) const {
    float l = std::max(x, b.x), t = std::max(y, b.y);
    return {l, t, std::max(0.f, std::min(x + w, b.x + b.w) - l), std::max(0.f, std::min(y + h, b.y + b.h) - t)};
}
Rect Rect::united(Rect b) const {
    if (empty())
        return b;
    if (b.empty())
        return *this;
    float l = std::min(x, b.x), t = std::min(y, b.y);
    return {l, t, std::max(x + w, b.x + b.w) - l, std::max(y + h, b.y + b.h) - t};
}
Rect Rect::inset(float k) const {
    return {x + k, y + k, w - 2 * k, h - 2 * k};
}
std::vector<Rect> split(Rect a, Axis axis, float gap, std::span<const float> lengths) {
    if (lengths.empty())
        return {};
    if (!std::isfinite(gap) || gap < 0)
        throw std::invalid_argument("Invalid layout gap");
    const bool x = axis == Axis::Horizontal;
    double stretch = 0, available = (x ? a.w : a.h) - double(gap) * (lengths.size() - 1);
    for (float n : lengths) {
        if (!std::isfinite(n))
            throw std::invalid_argument("Invalid layout size");
        if (n < 0)
            stretch -= n;
        else
            available -= n;
    }
    std::vector<Rect> result;
    result.reserve(lengths.size());
    float offset = x ? a.x : a.y;
    for (float n : lengths) {
        float extent = n < 0 ? float(-n * std::max(0., available) / stretch) : n;
        result.push_back((x ? Rect{offset, a.y, extent, a.h} : Rect{a.x, offset, a.w, extent}).clipped(a));
        offset += extent + gap;
    }
    return result;
}
Image::Image(std::uint32_t w, std::uint32_t h) : width(w), height(h) {
    if (!w || !h || std::uint64_t(w) * h > rgba.max_size() / 4)
        throw std::length_error("Invalid RGBA image dimensions");
    rgba.resize(std::size_t(w) * h * 4);
}
Image::Image(ImagePlan plan) {
    if (plan.inputs.empty() || plan.inputs.size() >= ImagePlan::max_slots || plan.steps.empty() ||
        plan.steps.size() > 1024)
        throw std::invalid_argument("Invalid image plan");
    std::array<bool, ImagePlan::max_slots> ready{};
    for (std::size_t i = 0; i < plan.inputs.size(); ++i) {
        const auto& img = plan.inputs[i];
        if (!img || !img->width || !img->height || (i && (img->width != width || img->height != height)))
            throw std::invalid_argument("Incompatible image inputs");
        // A stable filter prefix may provide the first texture. Bound
        // recursion to one prefix and keep masks and backing in host memory.
        if (img->compute) {
            const auto& inputs = img->compute->inputs;
            if (i || inputs.empty() || !inputs.front() || inputs.front()->compute)
                throw std::invalid_argument("Invalid cached image prefix");
        } else if (std::uint64_t(img->width) * img->height > img->rgba.size() / 4)
            throw std::invalid_argument("Incompatible image inputs");
        width = img->width;
        height = img->height;
        ready[i] = true;
    }
    for (const auto& op : plan.steps) {
        if (!op.kernel || !op.kernel->code || !op.kernel->bytes || !op.kernel->group_x || !op.kernel->group_y ||
            !op.span_x || !op.span_y || op.span_x > 256 || op.span_y > 256 ||
            std::uint64_t(op.kernel->group_x) * op.kernel->group_y > 1024 || op.source >= ready.size() ||
            op.base >= ready.size() || op.mask >= plan.inputs.size() || !ready[op.source] || !ready[op.base] ||
            op.output < plan.inputs.size() || op.output >= ready.size() || op.output == op.source ||
            op.output == op.base || op.uniforms.empty() || op.uniforms.size() > 1024 || op.uniforms.size() % 4)
            throw std::invalid_argument("Invalid image step");
        ready[op.output] = true;
    }
    color_space = plan.inputs[0]->color_space;
    compute = std::make_shared<const ImagePlan>(std::move(plan));
}
Palette palette(Theme t) {
    using C = Color;
    if (t == Theme::Dark)
        return {C::rgb(0x191b21),
                C::rgb(0x24272e),
                C::rgb(0x333740),
                C::rgb(0xf2f4fb),
                C::rgb(0xacb2c0),
                C::rgb(0x464b57),
                C::rgb(0xa6beff),
                C::rgb(0x18274c),
                C::rgb(0x42495a)};
    return {C::rgb(0xe5e8ee),
            C::rgb(0xf6f7fa),
            C::rgb(0xffffff),
            C::rgb(0x1b2030),
            C::rgb(0x586073),
            C::rgb(0xcdd2dd),
            C::rgb(0x3256b5),
            C::rgb(0xffffff),
            C::rgb(0xe4ebff)};
}
Point Affine::map(Point p) const {
    return {x.x * p.x + y.x * p.y + offset.x, x.y * p.x + y.y * p.y + offset.y};
}
Rect Affine::bounds(Rect r) const {
    const auto a = map({r.x, r.y});
    const auto b = map({r.x + r.w, r.y});
    const auto c = map({r.x, r.y + r.h});
    const auto d = map({r.x + r.w, r.y + r.h});
    const float l = std::min({a.x, b.x, c.x, d.x}), t = std::min({a.y, b.y, c.y, d.y});
    return {l, t, std::max({a.x, b.x, c.x, d.x}) - l, std::max({a.y, b.y, c.y, d.y}) - t};
}
Point Affine::unmap(Point p) const {
    const double determinant = double(x.x) * y.y - double(y.x) * x.y;
    if (!std::isfinite(determinant) || !determinant)
        throw std::invalid_argument("Singular drawing transform");
    const double dx = double(p.x) - offset.x, dy = double(p.y) - offset.y;
    return {float((dx * y.y - dy * y.x) / determinant), float((dy * x.x - dx * x.y) / determinant)};
}
void Painter::transformed_image(Rect r, Picture pic, const Affine& matrix, Color tint,
                                Sampling sampling, std::uint64_t source) {
    if (!pic || r.empty())
        return;
    const auto clip = matrix.bounds(r).clipped(clip_);
    if (clip.empty())
        return;
    Draw d;
    d.kind = Primitive::Image;
    d.rect = r;
    d.transform = matrix;
    d.clip = clip;
    d.color_space = source;
    d.fill = tint;
    d.sampling = sampling;
    d.image = std::move(pic);
    frame_.draws.push_back(std::move(d));
}
void Painter::paper(Rect r, Picture image, const Affine& tr, float fold, float radius, float skew, PaperFace face,
                    float opacity) {
    if (!image || clip_.empty() || r.empty() || !(opacity > 0) || !std::isfinite(fold) || !std::isfinite(radius) ||
        !std::isfinite(skew))
        return;
    Draw d;
    d.kind = Primitive::Image;
    d.rect = r;
    d.clip = clip_;
    d.transform = tr;
    d.image = std::move(image);
    d.fill = {1, 1, 1, std::min(opacity, 1.f)};
    d.fold = {std::clamp(fold, 0.f, 1.f), std::clamp(radius, .018f, .25f), std::clamp(skew, -.16f, .16f), float(face)};
    frame_.draws.push_back(std::move(d));
}
void Painter::projected_image(Picture image, const std::array<double, 9>& h, float opacity,
                              Sampling sampling, bool multiply, std::uint64_t source) {
    if (!image || clip_.empty() || !(opacity > 0)) return;
    const auto scale = std::max({std::abs(h[6]), std::abs(h[7]), std::abs(h[8])});
    if (!(scale > 0) || !std::isfinite(scale)) return;
    std::array<float, 9> a;
    for (unsigned i = 0; i < a.size(); ++i) {
        const double value = h[i] / scale;
        if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max()) return;
        a[i] = float(value);
    }
    Draw d;
    d.kind = multiply ? Primitive::Multiply : Primitive::Image;
    d.rect = {0, 0, 1, 1};
    d.clip = clip_;
    d.transform = {{a[0], a[3]}, {a[1], a[4]}, {a[2], a[5]}};
    d.weight = {a[6], a[7], a[8]};
    d.image = std::move(image);
    d.fill = {1, 1, 1, std::min(1.f, opacity)};
    d.sampling = sampling;
    d.color_space = source;
    frame_.draws.push_back(std::move(d));
}
Rect Painter::pixel_bounds(Rect r) const {
    if (r.empty()) return {};
    const auto s=scale();
    const float x=std::round(r.x*s),y=std::round(r.y*s);
    const float right=std::max(x+1.f,std::round((r.x+r.w)*s));
    const float bottom=std::max(y+1.f,std::round((r.y+r.h)*s));
    return {x/s,y/s,(right-x)/s,(bottom-y)/s};
}
void Painter::line(Point a, Point b, Color ink, float width) {
    const float dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
    if (!(width > 0) || !std::isfinite(len))
        return;
    const float radius = width / 2;
    if (!len) {
        box({a.x - radius, a.y - radius, width, width}, ink, radius);
        return;
    }
    Draw d;
    d.transform = {{dx / len, dy / len}, {-dy / len, dx / len}, a};
    d.kind = Primitive::Box;
    d.rect = {-radius, -radius, len + width, width};
    d.clip = d.transform.bounds(d.rect).clipped(clip_);
    if (d.clip.empty())
        return;
    d.fill = ink;
    d.radius = radius;
    frame_.draws.push_back(std::move(d));
}
void Painter::box(Rect r, Color c, float radius, Color edge, float stroke, std::uint64_t color_space) {
    auto clip = r.clipped(clip_);
    if (clip.empty())
        return;
    Draw d{};
    d.kind = Primitive::Box;
    d.rect = r;
    d.clip = clip;
    d.fill = c;
    d.color_space = color_space;
    d.border = edge;
    d.radius = std::clamp(radius, 0.f, std::min(r.w, r.h) * .5f);
    d.stroke = stroke;
    frame_.draws.push_back(std::move(d));
}
void Painter::glass(Rect r, Color tint, float radius, const Glass& g, Color uniform_base) {
    auto clip = r.clipped(clip_);
    if (clip.empty())
        return;
    Draw d{};
    d.kind = Primitive::Glass;
    d.rect = r;
    d.clip = clip;
    d.fill = tint;
    d.glass = g;
    d.glass_base = uniform_base;
    d.radius = std::clamp(radius, 0.f, std::min(r.w, r.h) * .5f);
    frame_.draws.push_back(std::move(d));
}
namespace {
float smooth_max(float a, float b, float k) {
    if (!(k > 0))
        return std::max(a, b);
    const float h = std::clamp(.5f + .5f * (b - a) / k, 0.f, 1.f);
    return std::lerp(a, b, h) + k * h * (1 - h);
}
double wet_area(double r, double x, double y) {
    const auto cap = [&](double h) {
        if (h >= r)
            return 0.;
        return r * r * std::acos(h / r) - h * std::sqrt(std::max(0., r * r - h * h));
    };
    double area = std::numbers::pi * r * r - cap(x) - cap(y);
    if (x * x + y * y < r * r) {
        const double end = std::sqrt(r * r - y * y);
        const auto integral = [&](double t) {
            return .5 * (t * std::sqrt(std::max(0., r * r - t * t)) + r * r * std::asin(std::min(1., t / r)));
        };
        area += integral(end) - integral(x) - (end - x) * y;
    }
    return area;
}
} // namespace
Point ArcBand::axis() const {
    const auto mid = start + std::clamp(sweep * .5f, -std::numbers::pi_v<float>, std::numbers::pi_v<float>);
    return {std::cos(mid), std::sin(mid)};
}
Point ArcBand::limit() const {
    const auto half = std::abs(sweep) * .5f;
    if (half >= std::numbers::pi_v<float>)
        return {-1, 0};
    return {std::cos(half), std::sin(half)};
}
Contour arc_band(Point center, float radius, float start, float sweep, float width) {
    Contour c;
    c.arc = ArcBand{center, radius, start, sweep, width};
    (void)c.bounds();
    return c;
}
namespace {
Point cap(const ArcBand& arc, Point axis, Point half, bool positive) {
    const float side = positive ? half.y : -half.y;
    return {arc.radius * (axis.x * half.x - axis.y * side), arc.radius * (axis.y * half.x + axis.x * side)};
}
Rect arc_bounds(const ArcBand& a) {
    if (!(a.radius > 0) || !(a.width > 0) || !std::isfinite(a.start) || !std::isfinite(a.sweep) ||
        !std::isfinite(a.center.x) || !std::isfinite(a.center.y) || !std::isfinite(a.radius + a.width))
        throw std::invalid_argument("Invalid arc band");
    const auto axis = a.axis(), half = a.limit();
    Rect r{};
    const auto add = [&](Point v) {
        r = r.united({a.center.x + v.x - a.width * .5f, a.center.y + v.y - a.width * .5f, a.width, a.width});
    };
    add(cap(a, axis, half, false));
    add(cap(a, axis, half, true));
    for (Point d : {Point{1, 0}, Point{-1, 0}, Point{0, 1}, Point{0, -1}})
        if (d.x * axis.x + d.y * axis.y >= half.x)
            add({a.radius * d.x, a.radius * d.y});
    return r;
}
float arc_depth(const ArcBand& a, Point p) {
    const auto axis = a.axis(), half = a.limit();
    p.x -= a.center.x;
    p.y -= a.center.y;
    const auto r = std::hypot(p.x, p.y);
    if (half.x <= -1 || p.x * axis.x + p.y * axis.y >= half.x * r)
        return a.width * .5f - std::abs(r - a.radius);
    const auto end = cap(a, axis, half, axis.x * p.y - axis.y * p.x >= 0);
    return a.width * .5f - std::hypot(p.x - end.x, p.y - end.y);
}
} // namespace
void Contour::add(GlassCircle c) {
    if (contact)
        throw std::invalid_argument("A liquid contact has one cap");
    if (arc)
        throw std::invalid_argument("Cannot add circles to an arc band");
    if (!std::isfinite(c.radius) || !std::isfinite(c.center.x) || !std::isfinite(c.center.y) ||
        !std::isfinite(c.opacity))
        throw std::invalid_argument("Nonfinite contour");
    if (c.radius <= 0 || c.opacity <= 0)
        return;
    if (count >= batch)
        throw std::length_error("Too many shapes in a contour");
    c.opacity = std::min(c.opacity, 1.f);
    circles[count++] = c;
}
Rect Contour::bounds() const {
    if ((count && arc) || count > batch || !std::isfinite(blend) || blend < 0 || !std::isfinite(curvature) ||
        curvature < 0)
        throw std::invalid_argument("Invalid contour geometry");
    if (contact) {
        const auto [spread, push] = *contact;
        const float force = std::hypot(push.x, push.y);
        if (arc || count != 1 || walls.empty() || !std::isfinite(spread.x) || !std::isfinite(spread.y) ||
            spread.x < 0 || spread.y < 0 || !(force <= .5f))
            throw std::invalid_argument("Invalid liquid contact");
        const auto& cap = circles.front();
        const float inv = 1.f / (1.f - .66f * force);
        const float w = (cap.radius + spread.y) * inv, h = (cap.radius + spread.x) * inv;
        Rect area{cap.center.x - w, cap.center.y - h, 2 * w, 2 * h};
        // A submerged centre can lie beyond its wall. Its shoulders may
        // still extend beyond the exposed height of the circular cap.
        if (spread.x > 0 && cap.center.x < walls.x)
            area.w = std::max(area.w, walls.x + spread.x - area.x);
        if (spread.x > 0 && cap.center.x > walls.x + walls.w)
            area = area.united({walls.x + walls.w - spread.x, area.y, spread.x, area.h});
        if (spread.y > 0 && cap.center.y < walls.y)
            area.h = std::max(area.h, walls.y + spread.y - area.y);
        if (spread.y > 0 && cap.center.y > walls.y + walls.h)
            area = area.united({area.x, walls.y + walls.h - spread.y, area.w, spread.y});
        return area.clipped(walls);
    }
    Rect r = arc ? arc_bounds(*arc) : Rect{};
    for (std::size_t i = 0; i < count; ++i) {
        auto& c = circles[i];
        const float a = c.radius + blend;
        r = r.united({c.center.x - a, c.center.y - a, 2 * a, 2 * a});
    }
    return walls.empty() ? r : r.clipped(walls);
}
namespace {
float fluid_depth(const Contour& lens, Point at) {
    const auto& cap = lens.circles.front();
    const auto [spread, push] = *lens.contact;
    const float gx = std::min(at.x - lens.walls.x, lens.walls.x + lens.walls.w - at.x);
    const float gy = std::min(at.y - lens.walls.y, lens.walls.y + lens.walls.h - at.y);
    if (gx < 0 || gy < 0)
        return std::min(gx, gy);
    const float round = lens.curvature;
    if (gx < round && gy < round) {
        const auto corner = round - std::hypot(round - gx, round - gy);
        if (corner < 0)
            return corner;
    }
    const float x = at.x - cap.center.x, y = at.y - cap.center.y;
    const float force = std::hypot(push.x, push.y);
    float d = cap.radius - std::hypot(x, y);
    if (force > .0001f) {
        // Compress the contact axis and stretch the tangent reciprocally.
        // A soft plane flattens just the side facing the obstacle.
        const float axis_x = push.x / force, axis_y = push.y / force;
        const float along = axis_x * x + axis_y * y;
        const float short_axis = 1.f - .66f * force;
        const float delta = along * (1.f / short_axis - short_axis);
        const float ellipse = cap.radius - std::hypot(short_axis * x + axis_x * delta, short_axis * y + axis_y * delta);
        d = -smooth_max(-ellipse, along - cap.radius * (1.f - force), cap.radius * force);
    }
    // Join the lens to the half-space outside each touched wall. Its
    // zero contour meets the wall tangentially. Bound the union so that
    // the unused part of the wall never becomes a clickable hairline.
    auto join = [d](float gap, float reach) {
        return reach > 0 && gap < reach ? std::min(d + reach, smooth_max(d, -gap, reach)) : d;
    };
    return std::max(join(gx, spread.x), join(gy, spread.y));
}
}  // namespace
float Contour::depth(Point p) const {
    if (contact)
        return fluid_depth(*this, p);
    float d = arc ? arc_depth(*arc, p) : -std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < std::min(count, batch); ++i) {
        auto& c = circles[i];
        auto next = c.radius - std::hypot(p.x - c.center.x, p.y - c.center.y);
        d = i ? smooth_max(d, next, blend) : next;
    }
    if (!walls.empty()) {
        for (float wall : {p.x - walls.x, walls.x + walls.w - p.x, p.y - walls.y, walls.y + walls.h - p.y})
            d = -smooth_max(-d, -wall, curvature);
    }
    return d;
}
Contour droplet(Point at, float r, Rect walls, Point adhesion, float curvature) {
    if (!std::isfinite(r) || r <= 0 || !std::isfinite(curvature) || curvature < 0 || walls.empty() ||
        !std::isfinite(adhesion.x) || !std::isfinite(adhesion.y))
        throw std::invalid_argument("Invalid droplet");
    Contour c;
    c.walls = walls;
    c.curvature = curvature;
    at.x = std::clamp(at.x + adhesion.x, walls.x, walls.x + walls.w);
    at.y = std::clamp(at.y + adhesion.y, walls.y, walls.y + walls.h);
    const double x = std::min(at.x - walls.x, walls.x + walls.w - at.x);
    const double y = std::min(at.y - walls.y, walls.y + walls.h - at.y);
    if (x < r || y < r) {
        const double target = std::numbers::pi * r * r;
        double lo = r, hi = 2. * r;
        for (int i = 0; i < std::numeric_limits<float>::digits; ++i) {
            const double test = (lo + hi) * .5;
            if (wet_area(test, x, y) < target)
                lo = test;
            else
                hi = test;
        }
        r = float(hi);
    }
    c.add({at, r, 1});
    return c;
}
void Painter::glass_shape(const Contour& c, Color tint, const Glass& g) {
    auto r = c.bounds();
    if (r.clipped(clip_).empty())
        return;
    glass(r, tint, 0, g);
    frame_.draws.back().cluster = std::make_shared<Contour>(c);
}
void Painter::shape(const Contour& c, Color fill, Color edge, float stroke) {
    auto r = c.bounds();
    if (r.clipped(clip_).empty())
        return;
    box(r, fill, 0, edge, stroke);
    frame_.draws.back().cluster = std::make_shared<Contour>(c);
}
void Painter::glass_circles(std::span<const GlassCircle> items, float blend, Color tint, const Glass& g) {
    while (!items.empty()) {
        Contour c;
        c.blend = blend;
        auto group = items.first(std::min(items.size(), Contour::batch));
        for (auto part : group)
            c.add(part);
        glass_shape(c, tint, g);
        items = items.subspan(group.size());
    }
}
void Painter::vertical_text(Rect r, std::string_view text, Color c, float size) {
    const auto clip = r.clipped(clip_);
    if (clip.empty() || text.empty() || !(size > 0))
        return;
    Draw d;
    d.kind = Primitive::Text;
    d.rect = {0, 0, r.h, r.w};
    d.transform = {{0, -1}, {1, 0}, {r.x, r.y + r.h}};
    d.clip = clip;
    d.text = text;
    d.fill = c;
    d.font_size = size;
    d.align = Align::Center;
    frame_.draws.push_back(std::move(d));
}
void Painter::text(Rect r, std::string_view text, Color c, float size, Align align) {
    auto clip = r.clipped(clip_);
    if (clip.empty() || text.empty() || !(size > 0))
        return;
    Draw d{};
    d.kind = Primitive::Text;
    d.rect = r;
    d.clip = clip;
    d.text = text;
    d.fill = c;
    d.font_size = size;
    d.align = align;
    frame_.draws.push_back(std::move(d));
}
void Painter::mask_outline(Rect r, Picture mask, const Affine& matrix, float phase) {
    const auto count = frame_.draws.size();
    transformed_image(r, std::move(mask), matrix, {1, 1, 1, 1}, Sampling::Nearest);
    if (frame_.draws.size() != count) {
        auto& draw = frame_.draws.back();
        draw.kind = Primitive::MaskOutline;
        draw.stroke = phase;
    }
}
void Painter::projected_outline(Picture mask, const std::array<double, 9>& h, float phase) {
    const auto count = frame_.draws.size();
    projected_image(std::move(mask), h, 1, Sampling::Nearest);
    if (frame_.draws.size() != count) {
        auto& draw = frame_.draws.back();
        draw.kind = Primitive::MaskOutline;
        draw.stroke = phase;
    }
}
void Painter::multiply(Rect r, Picture pic, float opacity, Sampling sampling) {
    const auto count = frame_.draws.size();
    image(r, std::move(pic), opacity, sampling);
    if (frame_.draws.size() != count)
        frame_.draws.back().kind = Primitive::Multiply;
}
void Painter::image(Rect r, Picture pic, float alpha, Sampling sampling) {
    auto clip = r.clipped(clip_);
    if (clip.empty() || !pic)
        return;
    Draw d{};
    d.kind = Primitive::Image;
    d.rect = r;
    d.clip = clip;
    d.image = std::move(pic);
    d.fill = {1, 1, 1, alpha};
    d.sampling = sampling;
    frame_.draws.push_back(std::move(d));
}
} // namespace spiderui

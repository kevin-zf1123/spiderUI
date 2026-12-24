#include <spiderui/text.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <limits>
#include <utility>

namespace spiderui {
namespace {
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
        color = {pixel[0] * color.r / 255, pixel[1] * color.g / 255, pixel[2] * color.b / 255,
                 pixel[3] * color.a / 255};
    } else if ((draw.kind != Primitive::Box && draw.kind != Primitive::Glass) || !draw.rect.contains(at))
        return base;
    return {std::lerp(base.r, color.r, color.a), std::lerp(base.g, color.g, color.a),
            std::lerp(base.b, color.b, color.a), 1};
}

float luminance(Color c) {
    static const auto transfer = [] {
        std::array<float, 1024> values{};
        for (std::size_t i = 0; i < values.size(); ++i) {
            const float x = float(i) / 1023;
            values[i] = x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f);
        }
        return values;
    }();
    auto linear = [](float x) { return transfer[std::size_t(std::clamp(x * 1023 + .5f, 0.f, 1023.f))]; };
    return .2126f * linear(c.r) + .7152f * linear(c.g) + .0722f * linear(c.b);
}

// Retain the ink spans, never the desktop image. Splitting the clip of
// the already shaped text preserves ligatures, RTL order and kerning.
struct InkSpans {
    std::string text;
    float size;
    unsigned width{};
    std::vector<std::pair<unsigned, unsigned>> spans;
};
const InkSpans& ink_spans(std::string_view text, float size) {
    static thread_local std::deque<InkSpans> cache;
    for (const auto& label : cache)
        if (label.size == size && label.text == text)
            return label;
    InkSpans label{std::string(text), size, 0, {}};
    auto alpha = rasterize_text(text, size);
    if (alpha && alpha->width && alpha->height) {
        label.width = alpha->width;
        unsigned start = 0;
        bool drawing = false;
        for (unsigned x = 0; x <= alpha->width; ++x) {
            bool painted = false;
            if (x < alpha->width)
                for (unsigned y = 0; y < alpha->height; ++y)
                    if (alpha->rgba[4 * (std::size_t(y) * alpha->width + x) + 3] > 14) {
                        painted = true;
                        break;
                    }
            if (painted && !drawing)
                start = x;
            if (!painted && drawing) {
                label.spans.emplace_back(start, x);
            }
            drawing = painted;
        }
    }
    if (cache.size() >= 96)
        cache.pop_front();
    cache.push_back(std::move(label));
    return cache.back();
}
struct Band {
    Rect bounds;
    std::array<Color, 25> sample{};
    bool dark_ink{}, halo{}, indirect{};
    void evaluate() {
        // Decide from a local neighbourhood rather than one RGB texel.
        float lo = 1, hi = 0;
        Color avg{};
        avg.r = avg.g = avg.b = 0;
        for (auto color : sample) {
            auto v = luminance(color);
            lo = std::min(lo, v);
            hi = std::max(hi, v);
            avg.r += color.r / sample.size();
            avg.g += color.g / sample.size();
            avg.b += color.b / sample.size();
        }
        const float l = luminance(avg);
        dark_ink = (l + .05f) * (l + .05f) >= .0525f;
        halo = indirect || (dark_ink ? lo < .175f : hi > .18333f);
    }
};
void shade(const Frame& frame, Rect bounds, std::span<Band> bands) {
    auto base = frame.panel_glass ? frame.panel_glass->background : Color::rgb(0x23252a);
    for (auto& band : bands)
        band.sample.fill(base);
    for (const auto& draw : frame.draws) {
        if ((draw.kind != Primitive::Image && draw.kind != Primitive::Box && draw.kind != Primitive::Glass) ||
            draw.clip.clipped(bounds).empty() || draw.fill.a <= 0)
            continue;
        for (auto& band : bands) {
            const auto r = band.bounds;
            if (r.clipped(draw.clip).empty())
                continue;
            if (draw.kind == Primitive::Image && draw.image && draw.image->compute) {
                band.indirect = true;
                continue;
            }
            // Stagger the probes so that a small checkerboard or an
            // alternating screen tone cannot alias every row of the label.
            for (unsigned j = 0; j < band.sample.size(); ++j) {
                const float u = (float(j % 5) + (.5f + float((j / 5 * 2 + j % 5) % 5)) / 5) * .2f;
                const float v = (float(j / 5) + (.5f + float((j * 3) % 5)) / 5) * .2f;
                Point at{r.x + r.w * u, r.y + r.h * (.25f + .5f * v)};
                band.sample[j] = sample(band.sample[j], draw, at);
            }
        }
    }
    for (auto& band : bands)
        band.evaluate();
}
}  // namespace

void Painter::control(Rect rect, Color fill, float radius, bool colored, Color border, float stroke) {
    if (rect.clipped(clip_).empty())
        return;
    const auto& style = frame_.panel_glass;
    if (!style) {
        box(rect, fill, radius, border, stroke);
        return;
    }
    auto optics = style->optics;
    optics.frost += optics.control_blur;
    optics.bevel = std::min(optics.bevel, 4.f);
    optics.thickness = std::min(optics.thickness, 6.f);
    optics.distance = std::min(optics.distance, 3.f);
    auto tint = colored ? fill : style->tint;
    const auto alpha = optics.control_opacity;
    tint.a = fill.a * (colored ? std::lerp(alpha, 1.f, .8f) : alpha);
    if (tint.a >= 1)
        box(rect, tint, radius);
    else {
        glass(rect, tint, radius, optics);
        frame_.draws.back().control_glass = true;
    }
    if (stroke > 0)
        box(rect, Color::rgb(0, 0), radius, border, stroke);
}
void Painter::capsule(Rect rect, Color fallback) {
    if (auto& style = frame_.panel_glass; style) {
        if (style->tint.a >= 1)
            box(rect, style->tint, rect.h * .5f);
        else
            glass(rect, style->tint, rect.h * .5f, style->optics);
    } else
        box(rect, fallback, rect.h * .5f);
}
Color Painter::contrast_ink(Rect r, Color fallback) const {
    if (r.empty() || r.clipped(clip_).empty())
        return fallback;
    Band band{r};
    shade(frame_, r, {&band, 1});
    return Color::rgb(band.dark_ink ? 0 : 0xffffff, fallback.a);
}
void Painter::contrast_text(Rect r, std::string_view string, Color fallback, float size, Align align) {
    auto area = r.clipped(clip_);
    if (area.empty() || string.empty() || !(size > 0))
        return;
    if (string.size() > 1536 || r.w < 4 || !std::isfinite(frame_.scale) || frame_.scale <= 0) {
        text(r, string, contrast_ink(r, fallback), size, align);
        return;
    }
    const auto scale = frame_.scale;
    const auto& label = ink_spans(string, size * scale);
    const float slack = r.w - label.width / scale;
    auto left = std::round(scale * (r.x + (align == Align::Right    ? slack
                                           : align == Align::Center ? slack * .5f
                                                                    : 0.f))) /
                scale;
    std::vector<Band> bands;
    bands.reserve(label.spans.size());
    for (auto [x, end] : label.spans) {
        auto part = Rect{left + x / scale, r.y, (end - x) / scale, r.h}.clipped(r);
        if (!part.empty())
            bands.push_back({part});
    }
    if (bands.empty())
        return;
    shade(frame_, r, bands);
    float x = r.x;
    for (std::size_t i = 0; i < bands.size();) {
        const bool dark = bands[i].dark_ink;
        bool edge = bands[i].halo;
        std::size_t next = i + 1;
        while (next < bands.size() && bands[next].dark_ink == dark) {
            edge |= bands[next].halo;
            ++next;
        }
        const auto last = bands[next - 1].bounds;
        const auto stop = next < bands.size()
                              ? std::round((last.x + last.w + bands[next].bounds.x) * .5f * scale) / scale
                              : r.x + r.w;
        auto run = clipped({x, r.y, stop - x, r.h});
        if (edge) {
            const auto rim = Color::rgb(dark ? 0xffffff : 0, .72f * fallback.a);
            const float delta = 1 / scale;
            for (auto offset : std::array<Point, 4>{{{delta, 0}, {-delta, 0}, {0, delta}, {0, -delta}}})
                run.text({r.x + offset.x, r.y + offset.y, r.w, r.h}, string, rim, size, align);
        }
        const auto ink = Color::rgb(dark ? 0 : 0xffffff, fallback.a);
        run.text(r, string, ink, size, align);
        // Keep the core of a thin antialiased glyph opaque over its halo.
        if (edge && fallback.a >= .999f)
            run.text(r, string, ink, size, align);
        x = stop;
        i = next;
    }
}
}  // namespace spiderui

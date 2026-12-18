#include <spiderui/ui.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace spiderui {
namespace {
// Unpolarized Fresnel reflectance for real dielectric indices.
double fresnel(double a, double b, double ci, double ct) {
    const double rs = (a * ci - b * ct) / (a * ci + b * ct);
    const double rp = (a * ct - b * ci) / (a * ct + b * ci);
    return (rs * rs + rp * rp) * .5;
}
void validate(const Glass& g) {
    if (!(g.bevel > 0 && g.thickness >= g.bevel && g.distance >= 0 && g.index - g.dispersion >= 1 &&
          g.dispersion >= 0 && g.frost >= 0 && g.caustic >= 0 && g.highlight >= 0 && g.samples > 0 &&
          g.samples <= INT32_MAX && double(float(g.samples)) == double(g.samples)) ||
        !std::isfinite(g.bevel + g.thickness + g.distance + g.index + g.dispersion + g.frost + g.caustic +
                       g.highlight))
        throw std::invalid_argument("Invalid glass dimensions, index or sampling");
}
} // namespace
Ray trace(const Glass& g, double d, double n) {
    validate(g);
    if (!std::isfinite(n) || n < 1 || !std::isfinite(d))
        throw std::invalid_argument("Invalid ray");
    if (n == 1)
        return {0, 1, false};
    // Orthographic ray through a circular fillet, then a planar exit face.
    const double sin_i = std::clamp(1 - d / g.bevel, 0., 1.);
    const double cos_i = std::sqrt(1 - sin_i * sin_i);
    const double sin_t = sin_i / n, cos_t = std::sqrt(1 - sin_t * sin_t);
    const double x = sin_i * cos_t - cos_i * sin_t, z = cos_i * cos_t + sin_i * sin_t;
    const double inside = g.thickness - g.bevel * (1 - cos_i);
    const double hit = inside * x / z;
    const double exit_sine = n * x;
    if (exit_sine >= 1) {
        // The base reflects this ray back towards the front surface.
        // The environment is represented by the rim highlight, not transmitted color.
        return {hit + g.thickness * x / z, 0, true};
    }
    const double exit_cos = std::sqrt(1 - exit_sine * exit_sine);
    const double transmission = (1 - fresnel(1, n, cos_i, cos_t)) * (1 - fresnel(n, 1, z, exit_cos));
    return {hit + g.distance * exit_sine / exit_cos, transmission, false};
}
OpticalProfile bake(const Glass& g, float scale) {
    validate(g);
    if (!std::isfinite(scale) || scale <= 0)
        throw std::invalid_argument("Invalid optical scale");
    OpticalProfile result;
    const double bins = std::ceil(double(g.bevel) * scale * g.samples);
    if (bins >= double(result.samples.max_size()))
        throw std::length_error("Glass profile is too large");
    const auto count = std::size_t(bins);
    result.samples.resize(count);
    const double step = g.bevel / double(count);
    // Forward-project the incident beam onto the underlying plane. Integrate
    // each ray's energy over a display pixel to avoid a singular fold caustic.
    std::vector<double> accum(count + 1);
    const double half_pixel = .5 / scale;
    auto bin = [&](double pos) { return std::size_t(std::clamp(std::floor(pos / step + .5), 0., double(count))); };
    for (std::size_t i = 0; i < count; ++i) {
        const double d = (i + .5) * step;
        const auto green = trace(g, d, g.index);
        const auto red = trace(g, d, double(g.index) - g.dispersion);
        const auto blue = trace(g, d, double(g.index) + g.dispersion);
        const double landing = d + green.offset;
        auto l = bin(landing - half_pixel), r = bin(landing + half_pixel);
        const double power = green.transmittance * step * scale;
        if (l < r) {
            accum[l] += power;
            accum[r] -= power;
        }
        for (double v : {red.offset, green.offset, blue.offset}) {
            if (!std::isfinite(v) || v > std::numeric_limits<float>::max())
                throw std::overflow_error("Optical offset cannot be represented");
            result.reach = std::max(result.reach, float(v));
        }
        // Negative displacement encodes total reflection for that wavelength.
        auto value = [](Ray ray) { return ray.internal_reflection ? -float(ray.offset) : float(ray.offset); };
        result.samples[i] = {value(red), value(green), value(blue), 0};
    }
    double energy = 0;
    for (std::size_t i = 0; i < count; ++i) {
        energy += accum[i];
        result.samples[i][3] = float(std::max(0., energy));
    }
    return result;
}
} // namespace spiderui

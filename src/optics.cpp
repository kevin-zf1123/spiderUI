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
          g.dispersion >= 0 && g.frost >= 0 && g.control_blur >= 0 && g.control_blur <= 24 && g.control_opacity >= 0 &&
          g.control_opacity <= 1 && g.caustic >= 0 && g.highlight >= 0 && g.samples > 0 && g.samples <= INT32_MAX &&
          double(float(g.samples)) == double(g.samples) && g.tension >= 0 && g.tension <= 1 &&
          (g.wavelengths == 3 || g.wavelengths == 5 || g.wavelengths == 15)) ||
        !std::isfinite(g.bevel + g.thickness + g.distance + g.index + g.dispersion + g.frost + g.caustic + g.highlight))
        throw std::invalid_argument("Invalid glass dimensions, index or sampling");
}
} // namespace
Ray trace(const Glass& g, double d, double n) {
    validate(g);
    if (!std::isfinite(n) || n < 1 || !std::isfinite(d))
        throw std::invalid_argument("Invalid ray");
    if (n == 1)
        return {0, 1, false};
    // Differentiate the height, not a table of displacements. The raised
    // profile has a vertical tangent at the wall and zero slope and curvature
    // where it meets the flat pane. Its inner shoulder bends rays back out.
    const double t=std::clamp(d/g.bevel,0.,1.), q=1-t;
    const double round=std::sqrt(std::max(0.,1-q*q));
    const double cap=std::sqrt(std::max(0.,1-q*q*q*q));
    const double shoulder=1+2.7*t*q*q*q;
    const double height=std::lerp(round,cap*shoulder,double(g.tension));
    double sin_i=1,cos_i=0;
    if(round>0 && cap>0) {
        const double slope=std::lerp(q/round,2*q*q*q*shoulder/cap+2.7*cap*q*q*(1-4*t),double(g.tension));
        cos_i=1/std::hypot(1.,slope);
        sin_i=slope*cos_i;
    }
    const double sin_t = sin_i / n, cos_t = std::sqrt(1 - sin_t * sin_t);
    const double x = sin_i * cos_t - cos_i * sin_t, z = cos_i * cos_t + sin_i * sin_t;
    const double inside = g.thickness - g.bevel * (1 - height);
    const double hit = inside * x / z;
    const double exit_sine = n * x;
    if (std::abs(exit_sine) >= 1) {
        // The base reflects this ray back towards the front surface.
        // The environment is represented by the rim highlight, not transmitted color.
        return {hit + g.thickness * x / z, 0, true};
    }
    const double exit_cos = std::sqrt(1 - exit_sine * exit_sine);
    const double transmission = (1 - fresnel(1, n, cos_i, cos_t)) * (1 - fresnel(n, 1, z, exit_cos));
    // The inner shoulder cannot show a sample from beyond its contact
    // line. Keep a true zero at the flat end and a finite footprint at TIR.
    return {std::max(-t*g.bevel,hit + g.distance * exit_sine / exit_cos), transmission, false};
}
OpticalProfile bake(const Glass& g, float scale) {
    validate(g);
    if (!std::isfinite(scale) || scale <= 0)
        throw std::invalid_argument("Invalid optical scale");
    OpticalProfile result;
    const double bins = std::ceil(double(g.bevel) * scale * g.samples);
    const auto wavelengths=g.dispersion>0 ? g.wavelengths : 3u;
    result.rows=1+(wavelengths-3+3)/4;
    if (bins >= double(result.samples.max_size()/result.rows))
        throw std::length_error("Glass profile is too large");
    const auto count = std::size_t(bins);
    result.samples.resize(count*result.rows);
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
        // A negative offset is a real return ray. Use a separate out-of-range
        // value for total internal reflection, which never reads the backdrop.
        auto value = [&](const Ray& ray) {
            if(ray.internal_reflection)return -std::numeric_limits<float>::max();
            if(!std::isfinite(ray.offset) || std::abs(ray.offset)>std::numeric_limits<float>::max())
                throw std::overflow_error("Optical offset cannot be represented");
            result.reach=std::max(result.reach,float(std::abs(ray.offset)));
            return float(ray.offset);
        };
        result.samples[i] = {value(red), value(green), value(blue), 0};
        // The same wavelength crosses both interfaces. Uniform index steps
        // correspond to uniform inverse squared wavelength in the D65 table.
        unsigned extra=0;
        for(unsigned j=1;j+1<wavelengths;++j) {
            if(j==wavelengths/2)continue;
            const auto index=double(g.index)+g.dispersion*(2.*j/(wavelengths-1)-1.);
            result.samples[(1+extra/4)*count+i][extra%4]=value(trace(g,d,index));
            ++extra;
        }
    }
    double energy = 0;
    for (std::size_t i = 0; i < count; ++i) {
        energy += accum[i];
        result.samples[i][3] = float(std::max(0., energy));
    }
    return result;
}
} // namespace spiderui

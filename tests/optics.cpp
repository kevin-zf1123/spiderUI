#include <spiderui/ui.hpp>
#include <cmath>
#include <numbers>
#include <iostream>
#include <stdexcept>
using namespace spiderui;
void expect(bool b, const char* s) {
    if (!b)
        throw std::runtime_error(s);
}
int main() {
    constexpr auto pi = std::numbers::pi_v<float>;
    const auto band = arc_band({100, 100}, 50, -pi / 2, pi, 16);
    expect(band.contains({150, 100}) && !band.contains({130, 100}) && !band.contains({50, 100}),
           "ring boundaries and angular limits");
    expect(band.contains({95, 50}) && !band.contains({90, 50}) && band.contains({100, 156}),
           "round ends on both sides");
    expect(band.bounds().contains({157, 100}) && !band.bounds().contains({90, 100}), "arc bounds");
    const auto rev = arc_band({100, 100}, 50, pi / 2, -pi, 16);
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 200; ++x)
            expect(band.contains({x + .5f, y + .5f}) == rev.contains({x + .5f, y + .5f}),
                   "negative sweep changed the track");
    auto ring = arc_band({50, 50}, 30, 0, pi * 2, 6);
    expect(ring.contains({20, 50}) && !ring.contains({50, 50}), "full ring");
    bool rejected = false;
    try {
        ring.add({{50, 50}, 10});
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    expect(rejected, "arc and dot contours must be distinct");
    Glass g;
    const auto center = trace(g, g.bevel, g.index);
    expect(center.offset == 0 && !center.internal_reflection, "normal incidence");
    const auto red = trace(g, g.bevel / 2, g.index - g.dispersion);
    const auto blue = trace(g, g.bevel / 2, g.index + g.dispersion);
    expect(blue.offset > red.offset && red.offset > 0, "dispersion in bevel");
    expect(blue.transmittance > 0 && blue.transmittance < 1, "partial reflection");
    expect(trace(g, 0, g.index).internal_reflection, "grazing incidence reflects at the back");
    auto profile = bake(g, 2);
    expect(profile.samples.size() == std::size_t(g.bevel * 2 * g.samples), "optical sampling density");
    g.index = 1;
    g.dispersion = 0;
    for (const auto& p : bake(g, 2).samples)
        expect(p[0] == 0 && p[1] == 0 && p[2] == 0, "index matched glass has no lensing");
    g.index = 1.5;
    g.distance = 0;
    g.thickness = g.bevel;
    bool concentrated = false;
    for (const auto& p : bake(g, 3).samples)
        concentrated |= p[3] > 1;
    expect(concentrated, "projected rays concentrate into a caustic");
    std::cout << "R/G/B paths, profile, reflection and energy checks passed\n";
}

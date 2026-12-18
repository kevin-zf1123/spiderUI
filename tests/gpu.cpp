#include <spiderui/window.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <iostream>
#include <stdexcept>
using namespace spiderui;
void check(bool b, const char* s) {
    if (!b)
        throw std::runtime_error(s);
}
#if defined(__APPLE__) && !defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
void compare_interactive(Offscreen& reference) {
    WindowOptions options;
    options.width = 410;
    options.height = 236;
    options.hidden = true;
    options.low_latency = true;
    Callbacks cb;
    Picture expected;
    int count = 0;
    bool change = false;
    cb.start = [&](Window& window) {
        Widget w{1, 0, Kind::Canvas, {0, 0, 410, 236}};
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0x262931));
            p.box({20, 15, 48, 68}, Color::rgb(change ? 0x2933ea : 0xe90d82), 4);
            p.box({145, 78, 20, 118}, Color::rgb(0x0fb082));
            p.glass({114, 80, 210, 85}, Color::rgb(0x7799d8, .4f), 12, Glass{});
            p.text({122, 108, 190, 25}, "Ink  •  へちま", Color::rgb(0xfcfcfe), 16, Align::Center);
        };
        window.scene().put(w);
    };
    cb.prepare_frame = [&](Window&, Frame& frame) { expected = reference.render(frame, frame.scale); };
    std::function<void(Window&)> capture = [&](Window& window) {
        window.request_capture([&, win = &window](Picture result) {
            check(result && expected && result->width == expected->width && result->height == expected->height,
                  "interactive Metal dimensions");
            check(result->rgba == expected->rgba, "interactive Metal and reference differ");
            if (++count == 1) {
                change = true;
                win->scene().invalidate(1, {20, 15, 48, 68});
                capture(*win);
            } else
                win->close();
        });
    };
    cb.layout = [&](Window& w) {
        if (!count)
            capture(w);
    };
    check(run(options, std::move(cb)) == 0 && count == 2, "incomplete interactive frames");
}
#endif
int main(int argc, char**) {
    try {
        Offscreen renderer(argc > 1 ? Backend::Vulkan : Backend::Automatic);
        {
            auto source = std::make_shared<Image>(2, 2);
            source->rgba = {255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,0,255};
            Frame frame{{0,0,100,110}};
            frame.damage.push_back(frame.viewport);
            Painter p(frame, frame.viewport);
            p.box(frame.viewport, Color::rgb(0));
            p.projected_image(source, {120,0,20, 0,80,20, 1,0,1}, 1, Sampling::Nearest);
            auto result = renderer.render(frame);
            auto at = [&](int x, int y) {
                const auto* v = result->rgba.data() + 4 * (y * result->width + x);
                return (int(v[0]) << 16) | (int(v[1]) << 8) | v[2];
            };
            // The color boundary is x=53 1/3 at u=.5, not the midpoint of
            // the projected span (45). Check both sides of the strip seam.
            check(at(49,27)==0xff0000 && at(57,24)==0x00ff00 &&
                  at(49,49)==0x0000ff && at(57,49)==0xffff00 &&
                  at(64,72)==0 && at(15,40)==0, "perspective image interpolation or clip");
        }
        Scene scene;
        for(float scale : {1.f,2.f}) {
            Scene chart;
            chart.resize(128,36);
            float position=0;
            Widget grid{1,0,Kind::Canvas,{0,0,128,36}};
            grid.paint=[&](Painter& paint,Rect r) {
                paint.box(r,Color::rgb(0));
                paint.box(paint.pixel_bounds({position,0,.45f,r.h}),Color::rgb(0xffffff));
            };
            chart.put(grid);
            for (int i=0;i<16;++i) {
                position=40+i/16.f;
                chart.invalidate();
                auto frame=renderer.render(chart.paint(scale),scale);
                unsigned energy{};
                for(unsigned x=0;x<frame->width;++x) energy+=frame->rgba[(10*frame->width+x)*4];
                check(energy==255,"a scrolling hairline changed brightness between device pixels");
            }
        }
        // On a Retina surface, 2.5 points used to place a second isolated
        // copy five device pixels away. A single line should fall off
        // continuously on either axis, including at half-pixel offsets.
        for (bool vertical : {false,true}) {
            Scene frost;
            frost.resize(96,96);
            Widget chart{1,0,Kind::Canvas,{0,0,96,96}};
            chart.paint=[vertical](Painter& p,Rect b){
                p.box(b,Color::rgb(0));
                p.box(vertical ? Rect{48,0,.5f,96}:Rect{0,48,96,.5f},Color::rgb(0xffffff));
                Glass g;
                g.frost=2.5f;
                g.highlight=0;
                p.glass({12,12,72,72},{0,0,0,0},10,g);
            };
            frost.put(chart);
            auto output=renderer.render(frost.paint(2),2);
            auto at=[&](unsigned offset) {
                const auto x=96+(vertical?offset:0);
                const auto y=96+(vertical?0:offset);
                return output->rgba[4*(y*output->width+x)];
            };
            check(at(0)>at(5) && at(5)>0, "frost did not spread a single device pixel");
            for (unsigned x=1;x<=10;++x)
                check(at(x)<=at(x-1),"secondary line in frosted glass");
        }
        scene.resize(380, 220);
        Widget w{1, 0, Kind::Canvas, {0, 0, 380, 220}};
        bool changed = false;
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, {0, 0, 1, 1});
            for (int i = 0; i < 20; ++i)
                p.box({float(i * 12 + 74), 35, 5, 150}, {0, 1, 0, 1});
            p.box({8, 8, 20, 15}, changed ? Color{1, 0, 0, 1} : Color{0, 1, 0, 1});
        };
        scene.put(w);
        auto a = renderer.render(scene.paint());
        check(a->rgba[0] == 0 && a->rgba[2] == 255 && a->rgba[3] == 255, "blue backdrop");
        check(a->rgba[(12 * 380 + 12) * 4 + 1] == 255, "top-left coordinate convention");
        changed = true;
        scene.invalidate(1, {8, 8, 20, 15});
        auto b = renderer.render(scene.paint());
        check(b->rgba[(12 * 380 + 12) * 4] == 255, "scissored update");
        scene.invalidate();
        auto full = renderer.render(scene.paint());
        check(full->rgba == b->rgba, "partial and complete frames are identical");
        Widget pane{2, 0, Kind::Panel, {100, 48, 160, 110}};
        pane.translucent = true;
        pane.radius = 22;
        scene.put(pane);
        auto glass = renderer.render(scene.paint());
        check(glass->rgba != full->rgba, "optical pass");
        scene.invalidate();
        check(glass->rgba == renderer.render(scene.paint())->rgba, "partial backdrop agrees with full redraw");
        auto g = scene.glass();
        g.frost = 0;
        scene.set_glass(g);
        check(renderer.render(scene.paint())->rgba != glass->rgba, "adjustable frost");
        scene.put({3, 2, Kind::Label, {12, 20, 132, 32}, 0, "文字 / Test"});
        auto text = renderer.render(scene.paint(2), 2);
        check(text->width == 760 && text->height == 440, "2x scale");
        check(text->rgba[2] == 255, "new scale repaints the entire visible area");
        scene.resize(391, 203);
        auto odd = renderer.render(scene.paint());
        check(odd->rgba[2] == 255 && odd->rgba[4 * 391 + 2] == 255, "non-aligned readback stride");
        auto data = std::make_shared<Image>(23, 17);
        for (unsigned i = 0; i < data->rgba.size(); i += 4) {
            data->rgba[i + 1] = std::uint8_t(i / 4 / 23);
            data->rgba[i + 3] = 255;
        }
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, {0, 0, 1, 1});
            p.box({15.3f, 20.4f, 32, 27}, changed ? Color{1, 0, 0, .65f} : Color{0, 1, 0, .5f});
            p.glass({29, 26, 105, 90}, Color{0, 0, 0, .3f}, 10, Glass{});
            p.image({290, 10, 23, 17}, data, 1, Sampling::Nearest);
        };
        scene.put(w);
        scene.invalidate();
        auto patterned = renderer.render(scene.paint());
        for (unsigned row = 0; row < 17; row++)
            check(patterned->rgba[((row + 10) * 391 + 295) * 4 + 1] == row, "unaligned image upload");
        changed = false;
        scene.invalidate(1, {15.3f, 20.4f, 32, 27});
        auto short_redraw = renderer.render(scene.paint());
        scene.invalidate();
        check(short_redraw->rgba == renderer.render(scene.paint())->rgba, "custom lenses and fractional damage");
        scene.clear();
        const Affine turn{{0, 1}, {-1, 0}, {140, 90}};
        auto pt = turn.unmap(turn.map({20, 15}));
        check(pt.x == 20 && pt.y == 15, "hit testing through rotation");
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0));
            p.transformed_image({0, 0, 23, 17}, data, turn, {1, 1, 1, 1}, Sampling::Nearest);
            p.transformed_image(
                {0, 0, 23, 17}, data, {{1, 0}, {0, -1}, {80, 100}}, {1, 1, 1, 1}, Sampling::Nearest);
            p.line({3, 4}, {33, 34}, Color::rgb(0xff0000), 3);
        };
        scene.put(w);
        auto rotated = renderer.render(scene.paint());
        for (unsigned row = 0; row < 17; ++row) {
            check(rotated->rgba[(95 * 391 + 139 - row) * 4 + 1] == row, "rotated image pixels");
            check(rotated->rgba[((99 - row) * 391 + 85) * 4 + 1] == row, "mirrored image pixels");
        }
        check(rotated->rgba[(14 * 391 + 13) * 4] == 255, "diagonal line");
        scene.invalidate(1, {115, 85, 20, 28});
        check(renderer.render(scene.paint())->rgba == rotated->rgba, "rotated damage");
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0));
            const GlassCircle spots[] = {{{72, 50}, 20}, {{115, 50}, 20}, {{210, 50}, 20}};
            p.glass_circles(spots, 12, Color::rgb(0xff0000), Glass{});
        };
        scene.put(w);
        auto merged = renderer.render(scene.paint());
        check(merged->rgba[(50 * 391 + 93) * 4] > 0, "neighboring glass lenses form a neck");
        check(merged->rgba[(50 * 391 + 169) * 4] == 0, "separated glass preserves backdrop");
        scene.invalidate(1, {72, 44, 32, 16});
        check(renderer.render(scene.paint())->rgba == merged->rgba, "lens cluster damage");
        std::weak_ptr<const Image> stale = data;
        data.reset();
        scene.invalidate(1, {10, 10, 6, 6});
        renderer.render(scene.paint());
        check(stale.expired(), "a replaced image stayed pinned by redraws elsewhere in the window");
        auto mask = std::make_shared<Image>(20, 20);
        for (unsigned y = 0; y < 20; ++y)
            for (unsigned x = 0; x < 20; ++x)
                mask->rgba[(y * 20 + x) * 4 + 3] = (x >= 7 && x < 13 && y >= 7 && y < 13) ? 0 : 255;
        float phase = 0;
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0xff0000));
            p.mask_outline({10, 10, 60, 60}, mask, {}, phase);
        };
        scene.put(w);
        auto outlined = renderer.render(scene.paint());
        phase = 4;
        scene.invalidate(1, {10, 10, 60, 60});
        auto advanced = renderer.render(scene.paint());
        auto changed_at = [&](int x, int y) {
            auto off = (y * 391 + x) * 4 + 1;
            return outlined->rgba[off] != advanced->rgba[off];
        };
        check(changed_at(10, 18) && changed_at(30, 40) && !changed_at(40, 40) && !changed_at(20, 20),
              "animated silhouette follows the outer and inner mask boundaries");
        // The same band supplies the touch area, glass lens and filled
        // track. Include a turn across zero and a long reversed sweep.
        for (float sweep : {0.f, 1.81f, -4.73f, 2 * std::numbers::pi_v<float>}) {
            auto band = arc_band({123, 91}, 61, -.8f, sweep, 23);
            w.paint = [&](Painter& p, Rect r) {
                p.box(r, Color::rgb(0));
                p.shape(band, Color::rgb(0xffffff));
            };
            scene.put(w);
            auto track = renderer.render(scene.paint());
            for (int y = 0; y < 175; ++y)
                for (int x = 30; x < 213; ++x) {
                    auto d = band.depth({x + .5f, y + .5f});
                    if (std::abs(d) > .5f)
                        check((track->rgba[(y * 391 + x) * 4] > 127) == (d > 0),
                              "arc hit test and GPU pixels disagree");
                }
            w.paint = [&](Painter& p, Rect r) {
                p.box(r, Color::rgb(0));
                p.glass_shape(band, Color::rgb(0xf3feff, .8f), Glass{});
            };
            scene.put(w);
            auto band_lens = renderer.render(scene.paint());
            check(band_lens->rgba[(47 * 391 + 165) * 4] && !band_lens->rgba[(91 * 391 + 123) * 4],
                  "glass arc missed its start cap or filled the centre");
            scene.invalidate(1, {149, 40, 31, 42});
            check(band_lens->rgba == renderer.render(scene.paint())->rgba, "partial glass arc changed shape");
        }
        auto contact = droplet({52, 52}, 42, {10, 10, 310, 170}, {-19, -19}, 11);
        check(contact.contains({11, 31}) && contact.contains({31, 11}) && !contact.contains({10, 10}) &&
                  !contact.contains({8, 50}) && contact.circles[0].radius > 42,
              "wet corner did not flatten and compensate area");
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0));
            p.shape(contact, Color::rgb(0xffffff));
        };
        scene.put(w);
        auto drop = renderer.render(scene.paint());
        for (int y = 0; y < 99; ++y)
            for (int x = 0; x < 99; ++x) {
                auto depth = contact.depth({float(x) + .5f, float(y) + .5f});
                if (std::abs(depth) > .5f)
                    check((drop->rgba[(y * 391 + x) * 4] > 127) == (depth > 0),
                          "GPU contour and touch shape disagree");
            }
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0));
            p.glass_shape(contact, Color::rgb(0xefffff, .8f), Glass{});
        };
        scene.put(w);
        auto lens = renderer.render(scene.paint());
        check(lens->rgba[(33 * 391 + 11) * 4] && !lens->rgba[(33 * 391 + 8) * 4],
              "glass surface spilled through wall");
#if defined(__APPLE__) && !defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
        if (argc == 1)
            compare_interactive(renderer);
#endif
        Scene palette;
        palette.resize(107, 79, 505);
        Widget panel{812, 0, Kind::Panel, {0, 0, 107, 79}};
        panel.surface = 505;
        panel.radius = 14;
        panel.translucent = true;
        palette.put(panel);
        auto alpha = renderer.render(palette.paint(1, 505, true));
        const auto inside = (26 * 107 + 21) * 4 + 3;
        check(alpha->rgba[3] == 0 && alpha->rgba[inside] > 0 && alpha->rgba[inside] < 255,
              "detached panel lost its background alpha or rounded corners");
        palette.invalidate(812, {18, 18, 42, 42});
        check(renderer.render(palette.paint(1, 505, true))->rgba == alpha->rgba, "partial changes accumulated opacity");
        // A restored palette can be expressed as pixels * (1 / DPI), while
        // snapping a dirty rectangle computes pixels / DPI. Those differ by
        // one float step on 150% displays, even for identical physical sizes.
        for (const bool clear : {true, false}) {
            for (const auto [width, dpi] : {std::pair{514, 1.5f}, {516, 1.25f}, {520, 1.5f}}) {
                palette.resize(width * (1.f / dpi), 211 * (1.f / dpi), 505);
                auto first = palette.paint(dpi, 505, clear);
                auto pixels = renderer.render(first, dpi);
                check(pixels->width == unsigned(width) && pixels->height == 211, "fractional DPI palette extent");
                palette.invalidate(812, {18, 18, 42, 42});
                auto next = palette.paint(dpi, 505, clear);
                if (!clear)
                    check(next.damage.size() == 1 && next.damage.front() != next.viewport,
                          "stable opaque panels stopped using partial refresh");
                check(renderer.render(next, dpi)->rgba == pixels->rgba, "fractional DPI panel refresh");
            }
        }
        std::cout << renderer.driver() << " pipeline and readback passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

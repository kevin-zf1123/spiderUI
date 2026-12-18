#include <spiderui/window.hpp>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace spiderui;

int main(int argc, char**) {
    try {
        int frames = 0, panel_frames = 0, panel_preparations = 0;
        bool stopped = false;
        bool secondary = argc > 1;
        WindowOptions options;
        options.title = "Window test";
        options.width = 380;
        options.height = 216;
        options.low_latency = true;
        options.center_title = true;
        Callbacks cb;
        auto begin = std::chrono::steady_clock::now();
        cb.start = [&](Window& win) {
            win.set_title("Drawing 019");
            win.on_shutdown([&] { stopped = true; });
            std::cout << "Driver " << win.driver() << '\n';
            if (secondary) {
                const PanelWindow panels[] = {{105, {40, 58, 230, 148}, "Test panel", true}};
                win.panel_windows(panels);
                Widget panel{23, 0, Kind::Panel, {0, 0, 230, 148}};
                panel.surface = 105;
                panel.translucent = true;
                win.scene().put(panel);
                win.scene().put({24, 23, Kind::Label, {12, 12, 190, 30}, 0, "Floating view"});
            }
        };
        cb.layout = [&](Window& win) {
            auto& s = win.scene();
            Widget canvas{42, 0, Kind::Canvas, s.viewport()};
            canvas.paint = [&](Painter& p, Rect r) {
                p.box(r, Color::rgb(0x21232e));
                p.box({float(8 + frames), 10, 93, 52}, Color::rgb(0x3d9af6));
                p.glass({42, 21, 180, 79}, Color::rgb(0x4f85dc, .5f), 12, Glass{});
                p.text({52, 60, 160, 28}, "Drawing 019", Color::rgb(0xffffff), 14);
            };
            s.put(canvas);
        };
        cb.idle = [&](Window& win) {
            if (std::chrono::steady_clock::now() - begin > std::chrono::seconds(15))
                throw std::runtime_error("No presentation callback");
            if (frames > 0)
                win.scene().invalidate(42, {7, 9, 108, 55});
        };
        cb.prepare_panel_frame = [&](Window& win, Id id, Frame& frame, bool changed) {
            if (id != 105 || (!panel_preparations && !changed) || frame.draws.empty() ||
                frame.scale != win.surface_scale(id))
                throw std::runtime_error("Invalid panel frame");
            if (changed && !win.set_surface_profile(id, win.surface_profile(id)))
                throw std::runtime_error("Panel profile");
            ++panel_preparations;
        };
        cb.panel_presented = [&](Window&, Id id) {
            if (id != 105 || ++panel_frames > panel_preparations)
                throw std::runtime_error("Unexpected panel submission");
        };
        cb.presented = [&](Window& win, const Frame& f) {
            if (f.draws.empty())
                throw std::runtime_error("No controls in frame");
            ++frames;
            if (secondary && frames == 4) {
                const PanelWindow panels[] = {{105, {71, 80, 281, 132}, "Resized view", true}};
                win.panel_windows(panels);
                win.scene().set_bounds(23, {0, 0, 281, 132});
            }
            if (frames >= 8 && (!secondary || panel_frames))
                win.close();
        };
        if (run(options, std::move(cb)) || !stopped || frames < 8 || (secondary && !panel_frames))
            throw std::runtime_error("Window lifecycle");
        std::cout << "Presented " << frames << " interactive and " << panel_frames << " panel frames\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

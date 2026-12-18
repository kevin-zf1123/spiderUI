#if defined(__APPLE__) && defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
#include <SDL3/SDL_main.h>
#endif
#include <spiderui/window.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace spiderui;
namespace {
Picture spectrum() {
    auto p = std::make_shared<Image>(1440, 960);
    for (unsigned y = 0; y < p->height; ++y)
        for (unsigned x = 0; x < p->width; ++x) {
            double u = double(x) / p->width, v = double(y) / p->height;
            double wave = v + .22 * std::sin(4 * u + v + .18) + .11 * std::cos(u * 8 - v * 3);
            double t = .5 + .5 * std::sin(9 * wave + u);
            double hue = .5 + .5 * std::cos(u * 3.4 - 2 * v);
            double stripe = std::sin(130 * wave + 2 * u);
            double glint = std::pow(std::max(0., stripe), 15);
            double grain = double((x * 347u + y * 263u + x * y * 613u) % 113) / 113.;
            double light = (.53 + .42 * t + .22 * glint + .035 * grain);
            const auto a = std::size_t(y * p->width + x) * 4;
            const auto byte = [](double value) { return std::uint8_t(std::clamp(value, 0., 255.)); };
            p->rgba[a] = byte(light * (49 + 201 * hue));
            p->rgba[a + 1] = byte(light * (164 + 31 * std::sin(wave * 9)));
            p->rgba[a + 2] = byte(light * (243 - 130 * hue + 26 * t));
            p->rgba[a + 3] = 255;
        }
    return p;
}
void save(const Picture& p, const std::string& path) {
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << p->width << " " << p->height << "\n255\n";
    for (std::size_t n = 0; n < p->rgba.size(); n += 4)
        out.write(reinterpret_cast<const char*>(p->rgba.data() + n), 3);
    if (!out)
        throw std::runtime_error("Write gallery capture");
}
} // namespace
int main(int argc, char** argv) {
    WindowOptions opts;
    opts.title = "spiderUI · Material study";
    opts.width = 960;
    opts.height = 650;
    std::string capture;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--vulkan")
            opts.backend = Backend::Vulkan;
        else if (arg == "--capture" && i + 1 < argc) {
            capture = argv[++i];
            opts.hidden = true;
        }
    }
    auto backdrop = spectrum();
    Callbacks cb;
    cb.start = [&](Window& win) {
        if (!capture.empty())
            win.request_capture([&](Picture p) {
                save(p, capture);
                win.close();
            });
    };
    cb.layout = [&](Window& win) {
        auto& s = win.scene();
        const auto v = s.viewport();
        s.clear();
        Widget base{1, 0, Kind::Canvas, v};
        base.paint = [backdrop](Painter& p, Rect box) { p.image(box, backdrop); };
        s.put(base);
        const float w = std::clamp(v.w - 24, 120.f, 324.f), x = std::max(12.f, v.w - w - 36),
                    y = std::max(16.f, (v.h - 484) / 2);
        Widget card{2, 0, Kind::Panel, {x, y, w, 484}, 2};
        card.translucent = true;
        card.radius = 24;
        s.put(card);
        Widget title{3, 2, Kind::Label, {24, 17, w - 48, 42}, 0, "Glass / 光学材质"};
        title.font_size = 21;
        s.put(title);
        Widget caption{4, 2, Kind::Label, {24, 56, w - 48, 24}, 0, "spiderUI    ·    " + std::string(win.driver())};
        s.put(caption);
        const char* names[] = {"Frost    磨砂", "Dispersion    色散", "Caustics    焦散", "Bevel    边缘曲率"};
        float Glass::* fields[] = {&Glass::frost, &Glass::dispersion, &Glass::caustic, &Glass::bevel};
        const double limits[] = {16, .24, 2, 16};
        for (unsigned i = 0; i < 4; ++i) {
            float top = 94.f + 65 * i;
            s.put({10 + i, 2, Kind::Label, {24, top, w - 48, 22}, 0, names[i]});
            Widget slider{20 + i, 2, Kind::Slider, {20, top + 22, w - 40, 29}};
            slider.minimum = i == 3 ? 1 : 0;
            slider.maximum = limits[i];
            slider.value = s.glass().*fields[i];
            slider.on_event = [member = fields[i]](Scene& s, Id id, const Event& e) {
                if (e.type == Input::Change) {
                    auto g = s.glass();
                    g.*member = float(s.get(id).value);
                    s.set_glass(g);
                }
            };
            s.put(slider);
        }
        Widget mode{30, 2, Kind::Dropdown, {22, 361, w - 44, 34}};
        mode.items = {"Dark / 深色", "Light / 浅色"};
        mode.value = s.theme() == Theme::Dark ? 0 : 1;
        mode.on_event = [](Scene& s, Id id, const Event& e) {
            if (e.type == Input::Change)
                s.set_theme(s.get(id).value ? Theme::Light : Theme::Dark);
        };
        s.put(mode);
        Widget sync{
            31, 2, Kind::Button, {22, 415, (w - 52) / 2, 40}, 0, win.vsync() ? "VSync · On" : "VSync · Off"};
        sync.tip = "Toggle presentation timing";
        sync.on_event = [&win](Scene& s, Id id, const Event& e) {
            if (e.type == Input::Action) {
                bool ok = win.set_vsync(!win.vsync());
                s.set_text(id, ok ? (win.vsync() ? "VSync · On" : "VSync · Off") : "VSync only");
            }
        };
        s.put(sync);
        Widget help{32, 2, Kind::Button, {w / 2 + 4, 415, (w - 52) / 2, 40}, 0, "About"};
        help.selected = true;
        help.on_event = [](Scene& s, Id, const Event& e) {
            if (e.type != Input::Action)
                return;
            Rect v = s.viewport();
            float w = std::min(v.w - 20, 340.f);
            Widget m{40, 0, Kind::Modal, {(v.w - w) / 2, (v.h - 158) / 2, w, 158}};
            m.on_event = [](Scene& s, Id id, const Event& e) {
                if (e.type == Input::Dismiss)
                    s.remove(id);
            };
            s.put(m);
            s.put({41, 40, Kind::Label, {20, 24, w - 40, 38}, 0, "spiderUI   /   Material study"});
            Widget ok{42, 40, Kind::Button, {20, 86, w - 40, 42}, 0, "Close"};
            ok.on_event = [](Scene& s, Id, const Event& e) {
                if (e.type == Input::Action)
                    s.remove(40);
            };
            s.put(ok);
            s.focus(42);
        };
        s.put(help);
        if (x > 360) {
            Widget sheet{50, 0, Kind::Panel, {36, v.h * .35f, x - 95, 116}, 1};
            sheet.translucent = true;
            sheet.radius = 36;
            s.put(sheet);
            Widget label{51, 50, Kind::Label, {28, 18, x - 150, 46}, 0, "spiderUI"};
            label.font_size = 33;
            s.put(label);
            s.put({52,
                   50,
                   Kind::Label,
                   {30, 64, x - 155, 30},
                   0,
                   "C++    /    Metal + Vulkan    /    Optical glass"});
        }
    };
    try {
        return run(opts, std::move(cb));
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

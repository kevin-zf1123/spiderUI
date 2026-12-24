#include "../src/placement.hpp"
#include "../src/window_controls.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <iostream>

using namespace spiderui;
using namespace spiderui::detail;
namespace {
void require(bool ok,const char* what) {
    if(!ok)throw std::runtime_error(what);
}
}
int main() try {
    using Layout = WindowControls::Layout;
    for (auto layout : {Layout::Mac, Layout::Windows, Layout::Right}) {
        using Part = WindowControls::Part;
        const bool leftSide = layout == Layout::Mac;
        WindowControls buttons(layout);
        const Rect area{0, 0, 1024, 720};
        auto input = [&](Input what, Point pos, bool busy = false) {
            Event e{};
            e.position = pos;
            e.type = what;
            e.button = 1;
            e.buttons = what == Input::Down;
            return buttons.input(area, e, busy);
        };
        const Point close{leftSide ? 24.f : 1000.f, 24};
        const Point grip{leftSide ? 96.f : 928.f, 24};
        const Point near{close.x, 7};
        for (bool zoomed : {false, true}) {
            for (float x : {440.f, 512.f, 584.f}) {
                require(buttons.edge(area, {x, 7}, zoomed) == SDL_HITTEST_DRAGGABLE &&
                            buttons.edge(area, {x, 21}, zoomed) == SDL_HITTEST_DRAGGABLE,
                        "central window grip is too thin");
                require(buttons.edge(area, {x, 25}, zoomed) == SDL_HITTEST_NORMAL,
                        "window drag stole the first row of controls");
            }
        }
        require(buttons.edge(area, {512, 2}, false) == SDL_HITTEST_RESIZE_TOP,
                "top resize edge was lost");
        Frame idle{area};
        buttons.paint(idle, Theme::Dark, false);
        require(std::ranges::any_of(idle.draws, [](const auto& d) {
                    return d.rect.contains({512, 14}) && d.rect.w >= 60 && d.rect.h >= 3;
                }), "window grip hidden before hover");
        require(!input(Input::Down, close).consumed && !input(Input::Up, close).consumed,
                "invisible corner controls stole a click");
        input(Input::Move, near, true);
        require(!buttons.visible(), "revealed during a panel drag");
        input(Input::Move, near);
        require(buttons.visible() && buttons.hit(area, close) == Part::Close, "wrong close side");
        require(buttons.edge(area, grip, false) == SDL_HITTEST_DRAGGABLE, "missing window grip");
        require(buttons.edge(area, {1022, 718}, false) == SDL_HITTEST_RESIZE_BOTTOMRIGHT &&
                    buttons.edge(area, {1022, 718}, true) == SDL_HITTEST_NORMAL,
                "window sizing hit");
        Frame frame{area};
        buttons.paint(frame, Theme::Light, false);
        require(std::ranges::count(frame.draws, Primitive::Glass, &Draw::kind) == 4, "glass controls");
        require(input(Input::Down, close).consumed && input(Input::Up, grip).activate == Part::Outside,
                "dragging out triggered close");
        require(input(Input::Down, close).consumed && input(Input::Up, close).activate == Part::Close, "close missing");
        for (int i = 0; i < 2; ++i) {
            Point p{(leftSide ? 48.f : 952.f) + 24 * i, 24};
            input(Input::Move, near);
            input(Input::Down, p);
            const bool zoom = layout == Layout::Windows ? i == 0 : i == 1;
            const auto hue = Color::rgb(zoom ? 0x2bc755 : 0xffbd21, .78f);
            require(std::ranges::any_of(frame.draws, [&](const Draw& d) {
                        return d.kind == Primitive::Glass && d.rect.contains(p) && d.fill == hue;
                    }), "window control color and position");
            require(input(Input::Up, p).activate == (zoom ? Part::Fullscreen : Part::Minimize),
                    "green must enter fullscreen, yellow must minimize");
            if (zoom) {
                input(Input::Move, near);
                Event option{Input::Down, Device::Mouse};
                option.position = p;
                option.modifiers = Alt;
                option.button = 1;
                buttons.input(area, option, false);
                option.type = Input::Up;
                option.modifiers = 0;
                require(buttons.input(area, option, false).activate == Part::Zoom, "Option green must maximize");
            }
        }
        require(!buttons.compositor_press(area, {512, 14}, 100'000'000) &&
                    buttons.compositor_press(area, {514, 15}, 302'000'000) &&
                    !buttons.compositor_press(area, {512, 14}, 400'000'000) &&
                    !buttons.compositor_press(area, {512, 14}, 950'000'000) &&
                    !buttons.compositor_press(area, {580, 14}, 990'000'000) &&
                    !buttons.compositor_press(area, grip, 1'010'000'000),
                "compositor double press ignored time, position or target");
        Event grip_click{Input::Down, Device::Mouse};
        grip_click.position = {512, 15};
        grip_click.button = 1;
        grip_click.clicks = 2;
        require(buttons.input(area, grip_click, false).consumed, "grip press leaked to the drawing");
        grip_click.type = Input::Up;
        require(buttons.input(area, grip_click, false).activate == Part::Zoom, "double-click did not zoom");
        input(Input::Move, near);
        input(Input::Move, {560, 250});
        require(!buttons.visible(), "controls stayed open away from corner");
    }
    const Monitor primary{{0,37,1512,895},1,"Built-in"};
    auto left=Monitor{{-1920,0,1920,1040},1,"Panel"};
    const Borders edges{29,1,1,1};
    const std::array desktop{primary,left};
    WindowPlacement last{{-1803,62,1125,826},left.work,"Panel",1,true,false};
    require(last.valid() && restore_bounds(last,desktop,edges)==last.bounds,"negative desktop origin");
    auto across=last;
    across.bounds.x=-410;
    require(restore_bounds(across,desktop,edges)==across.bounds,"spanning window jumped on reopen");
    const auto off = [&](Rect b) {
        return restore_bounds({b, primary.work, primary.name, 1, true, false}, std::array{primary});
    };
    require(off({-250, 50, 1000, 600}) == Rect{0, 50, 1000, 600}, "traffic lights outside monitor");
    require(off({20, 0, 1100, 600}) == Rect{20, 37, 1100, 600}, "grip hidden by menu bar");
    require(off({1030, 505, 812, 621}) == Rect{700, 311, 812, 621}, "bottom and right edges outside monitor");
    require(off({-80, -30, 2048, 1400}) == primary.work, "oversize window must fit desktop work area");
    auto unplugged=restore_bounds(last,std::array{primary},edges);
    require(unplugged.x>=primary.work.x && unplugged.y>=primary.work.y+29 &&
            unplugged.x+unplugged.w<=primary.work.x+primary.work.w &&
            unplugged.y+unplugged.h<=primary.work.y+primary.work.h,"unplugged desktop stranded the title");
    auto above=left;
    above.work={52,-1040,1920,1040};
    auto moved=restore_bounds(last,std::array{primary,above},edges);
    require(moved.x==last.bounds.x+1972 && moved.y==last.bounds.y-1040,"same display moved");
    auto small=Monitor{{0,0,1366,728},1.5f,"Panel"};
    auto fit=restore_bounds(last,std::array{small},{36,8,8,8});
    require(fit.x>=8 && fit.y>=36 && fit.x+fit.w<=1358 && fit.y+fit.h<=720,"small desktop clipping");
    last.bounds.w=780;last.bounds.h=400;
    auto scaled=restore_bounds(last,std::array{small},edges);
    require(scaled.w==1170 && scaled.h==600,"content scaling lost");
    last.positioned=false;last.work_area={};last.bounds={0,0,697,502};
    require(restore_bounds(last,desktop)==last.bounds,"compositor placement");
    last.bounds.x=std::numeric_limits<float>::infinity();
    require(!last.valid() && restore_bounds(last,desktop).empty(),"non-finite origin");
    last.bounds={0,0,0,440};
    require(!last.valid(),"zero width");
    last.bounds={0,0,640,460};last.content_scale=0;
    require(!last.valid(),"zero content scale");
    std::cout<<"Desktop placement passed\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}

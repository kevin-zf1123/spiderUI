#include <spiderui/ui.hpp>
#include <algorithm>
#include <stdexcept>
#include <iostream>
using namespace spiderui;
void check(bool b, const char* s) {
    if (!b)
        throw std::runtime_error(s);
}
void scroll_during_drag() {
    for (auto device : {Device::Mouse, Device::Touch, Device::Pen}) {
        Scene s;
        s.resize(240, 140);
        int released = 0, cancelled = 0, activated = 0;
        Widget rail{1, 0, Kind::Group, {0, 0, 190, 58}};
        rail.on_event = [&](auto&, Id, const Event& e) {
            if (e.type == Input::Up || e.type == Input::Cancel)
                check(e.pointer == 17 && e.device == device, "lost original drag pointer");
            released += e.type == Input::Up;
            cancelled += e.type == Input::Cancel;
        };
        s.put(rail);
        s.put({2, 1, Kind::Group, {0, 0, 600, 58}});
        Widget button{3, 2, Kind::Button, {12, 6, 45, 46}};
        button.context_menu = true;
        button.on_event = [&](auto&, Id, const Event& e) { activated += e.type == Input::Action; };
        s.put(button);
        s.put({4, 0, Kind::Panel, {200, 0, 30, 30}});
        Event e{Input::Down, device, 17};
        e.button = 1;
        e.position = {24, 20};
        s.dispatch(e);
        check(s.captured() == 3 && !s.transfer_drag(4) && !s.transfer_drag(2) && s.captured() == 3,
              "unrelated or noninteractive target stole a drag");
        check(s.transfer_drag(1) && s.captured() == 1, "visible ancestor did not take the drag");
        s.set_bounds(2, {-240, 0, 600, 58});
        s.tick(std::chrono::steady_clock::now() + std::chrono::seconds(1));
        check(s.captured() == 1 && !cancelled, "clipping the source cancelled the ancestor");
        e.type = Input::Up;
        e.position = {184, 18};
        s.dispatch(e);
        check(!s.captured() && released == 1 && !activated && !cancelled, "drag fired an action or lost release");
        s.set_bounds(2, {0, 0, 600, 58});
        e.type = Input::Down;
        e.position = {24, 20};
        s.dispatch(e);
        check(s.transfer_drag(1), "second transfer");
        s.set_visible(1, false);
        check(!s.captured() && cancelled == 1, "hidden drag owner retained capture");
    }
}
void scrolling() {
    Scene s;
    s.resize(400, 240);
    s.put({1, 0, Kind::Panel, {40, 20, 200, 140}});
    s.put({2, 1, Kind::Group, {0, 30, 200, 110}});
    s.put({3, 2, Kind::Button, {10, 0, 160, 28}});
    s.put({4, 2, Kind::Button, {10, 205, 160, 28}});
    s.set_vertical_scroll(2, 240, 0, 24);
    s.focus(3);
    s.paint();
    Event wheel{Input::Wheel};
    wheel.position = {62, 64};
    wheel.wheel.y = -6;
    check(s.hit(wheel.position) == 3 && s.dispatch(wheel), "wheel over child");
    check(s.scroll_y(2) == 130 && s.bounds(4).y == 125 && s.hit({60, 140}) == 4, "scroll clamp, hit and layout");
    check(!s.focused(), "scrolled out field loses focus");
    check(s.paint().damage == std::vector<Rect>{{40, 50, 200, 110}}, "scroll invalidates content only");
    s.invalidate(4, {2, 5, 10, 12});
    check(s.paint().damage == std::vector<Rect>{{52, 130, 10, 12}}, "local damage follows scroll");
    Event drag{Input::Down, Device::Pen, 8};
    drag.position = {235, 145};
    std::vector<Event> deferred;
    s.on_input([&](const Event& e) {
        deferred.push_back(e);
        return true;
    });
    check(s.dispatch(drag) && !s.captured() && deferred.size() == 1, "deferred down captured early");
    s.on_input({});
    s.dispatch(deferred.front());
    check(s.captured() == 2, "pen captures scroll thumb");
    drag.type = Input::Move;
    drag.position.y = 0;
    s.dispatch(drag);
    drag.type = Input::Up;
    s.dispatch(drag);
    check(!s.captured() && s.scroll_y(2) == 0 && s.hit(wheel.position) == 3, "dragging to start");
    s.set_enabled(3, false);
    wheel.wheel.y = -1;
    s.dispatch(wheel);
    check(s.scroll_y(2) == 24, "disabled child permits panel scroll");
    s.put({5, 0, Kind::Modal, {275, 5, 120, 120}});
    s.dispatch(wheel);
    check(s.scroll_y(2) == 24, "modal prevents scrolling underlying panels");
    s.remove(5);
    s.set_bounds(2, {0, 30, 200, 240});
    check(s.scroll_y(2) == 0, "resize clamps scroll position");
    s.set_bounds(2, {0, 30, 200, 110});
    s.set_vertical_scroll(1, 240, 0, 20);
    s.set_vertical_scroll(2, 240, 130, 30);
    s.dispatch(wheel);
    check(s.scroll_y(1) == 20 && s.scroll_y(2) == 130, "wheel reaches outer group at inner boundary");
}
void modal_canvas_zoom() {
    Scene scene;
    scene.resize(320, 250);
    scene.put({1, 0, Kind::Modal, {10, 10, 300, 230}});
    scene.put({2, 1, Kind::Group, {0, 0, 300, 200}});
    scene.set_vertical_scroll(2, 400, 0, 24);
    Widget canvas{3, 2, Kind::Canvas, {10, 20, 185, 160}};
    canvas.accepts_trackpad = true;
    int wheel{}, magnify{};
    canvas.on_event = [&](auto&, Id, const Event& e) {
        wheel += e.type == Input::Wheel;
        magnify += e.type == Input::Magnify;
    };
    scene.put(std::move(canvas));
    Event zoom{Input::Wheel};
    zoom.position = {55, 60};
    zoom.wheel.y = -1;
    scene.dispatch(zoom);
    auto pinch = zoom;
    pinch.type = Input::Magnify;
    pinch.device = Device::Trackpad;
    pinch.wheel.y = 1.25f;
    scene.dispatch(pinch);
    check(wheel == 1 && magnify == 1 && !scene.scroll_y(2), "zoom scrolled the modal");
    zoom.position.x = 230;
    scene.dispatch(zoom);
    check(wheel == 1 && scene.scroll_y(2) == 24, "modal stopped scrolling outside the canvas");
}
void touch_scroll() {
    Scene s;
    s.resize(300, 240);
    s.put({1, 0, Kind::Group, {10, 10, 260, 180}});
    unsigned actions{};
    Widget button{2, 1, Kind::Button, {20, 65, 200, 65}};
    button.on_event = [&](auto&, Id, const Event& e) {
        if (e.type == Input::Action)
            ++actions;
    };
    s.put(button);
    s.set_vertical_scroll(1, 470, 0);
    auto feed = [&](Input phase, float y) {
        Event event{phase, Device::Touch, 5};
        event.position = {95, y};
        s.dispatch(event);
    };
    feed(Input::Down, 115);
    feed(Input::Move, 45);
    feed(Input::Up, 24);
    check(s.scroll_y(1) == 91 && !actions && !s.captured(), "scroll past button without activating it");
    feed(Input::Down, 21);
    feed(Input::Up, 21);
    check(actions == 1, "touch after scrolling");
    s.put({3, 1, Kind::Slider, {20, 200, 200, 45}});
    feed(Input::Down, 130);
    feed(Input::Move, 77);
    feed(Input::Up, 54);
    check(s.get(3).value == 0 && s.scroll_y(1) == 167, "vertical swipe changed slider");
    s.put({4, 0, Kind::Dropdown, {10, 10, 240, 36}, 2});
    Widget drop = s.get(4);
    drop.items = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10"};
    s.put(drop);
    feed(Input::Down, 23);
    feed(Input::Up, 23);
    feed(Input::Down, 195);
    feed(Input::Move, 125);
    feed(Input::Up, 105);
    check(s.popup() == 4 && s.get(4).value == 0, "list drag committed an item");
    auto first_row=s.popup_bounds().y+12;
    feed(Input::Down, first_row);
    feed(Input::Up, first_row);
    check(!s.popup() && s.get(4).value == 3, "pick a scrolled drop-down item");
}
void swipe_choices(){
    Scene s;
    s.resize(368,226);
    s.put({1,0,Kind::Panel,{0,0,368,226}});
    s.set_vertical_scroll(1,480,0);
    Widget w{2,1,Kind::Dropdown,{290,177,54,33}};
    for (int i=0;i<26;++i)w.items.push_back("Choice "+std::to_string(i));
    w.flip_choices=true;
    w.swatches={Color::rgb(0,0),Color::rgb(0x0088ff)};
    int changes=0;
    w.on_event=[&](auto&,auto,const Event& e){if(e.type==Input::Change)++changes;};
    s.put(w);
    auto send=[&](Input phase,Device device,float x,float y,float wheel=0) {
        Event e{phase,device,7};e.position={x,y};e.wheel.y=wheel;s.dispatch(e);
    };
    send(Input::Wheel,Device::Mouse,310,185,-2);
    check(s.get(2).value==2 && changes==1 && !s.scroll_y(1),"wheel escaped into parent");
    send(Input::Down,Device::Pen,310,185);
    send(Input::Move,Device::Pen,310,126);
    check(s.get(2).value==2 && changes==1,"drag published an intermediate choice");
    send(Input::Up,Device::Pen,310,126);
    check(!s.popup() && s.get(2).value==4 && changes==2,"pen flip");
    send(Input::Down,Device::Touch,301,185);
    send(Input::Move,Device::Touch,350,185);
    send(Input::Up,Device::Touch,350,185);
    check(!s.popup() && s.get(2).value==2 && changes==3,"touch flip");
    send(Input::Down,Device::Touch,301,185);
    send(Input::Up,Device::Touch,301,185);
    auto b=s.popup_bounds();
    check(s.popup()==2 && b.y+b.h<177 && b.x+b.w<=368 && b.x<290,"popover did not shift and flip");
    auto x=b.x+56,y=b.y+106;
    send(Input::Down,Device::Pen,x,y);
    send(Input::Move,Device::Pen,x,y-60);
    send(Input::Up,Device::Pen,x,y-60);
    check(s.popup()==2 && changes==3,"pen scroll committed an item");
    send(Input::Wheel,Device::Mouse,x,y,-1);
    send(Input::Down,Device::Touch,x,b.y+10);
    send(Input::Up,Device::Touch,x,b.y+10);
    check(!s.popup() && s.get(2).value==3 && changes==4,"popup selection from shifted list");
    send(Input::Down,Device::Pen,315,185);
    send(Input::Move,Device::Pen,315,50);
    send(Input::Cancel,Device::Pen,315,50);
    check(!s.captured() && changes==4 && s.get(2).value==3,"cancel changed selection");
    send(Input::Down,Device::Pen,310,185);
    send(Input::Move,Device::Pen,318,185);
    send(Input::Up,Device::Pen,318,185);
    check(s.popup()==2 && changes==4,"pen jitter changed a dropdown instead of opening it");
    s.dismiss();
    for(auto device:{Device::Mouse,Device::Trackpad}) {
        s.set_vertical_scroll(1,480,0,20);
        Event scroll{device==Device::Mouse?Input::Wheel:Input::Pan,device};
        scroll.position={310,161};
        scroll.wheel.y=device==Device::Mouse?-1.f:-20.f;
        scroll.time_ns=1000000000;
        const auto value=s.get(2).value;
        s.dispatch(scroll);
        check(s.scroll_y(1)==20 && s.hit(scroll.position)==2,"panel did not bring dropdown under cursor");
        scroll.time_ns+=85000000;
        s.dispatch(scroll);
        check(s.scroll_y(1)==40 && s.get(2).value==value,"inertia changed the option under the pointer");
        scroll.time_ns+=330000000;
        scroll.wheel.y=device==Device::Mouse?-1.f:-32.f;
        s.dispatch(scroll);
        check(s.scroll_y(1)==40 && s.get(2).value>value,"fresh scroll over the control was swallowed");
    }
}
void touch_release() {
    Scene s;
    s.resize(320, 180);
    int menus = 0;
    Widget grid{1, 0, Kind::Canvas, {0, 0, 300, 160}};
    grid.tip = "Timeline controls";
    grid.context_menu = true;
    grid.on_event = [&](auto&, Id, const Event& e) { menus += e.type == Input::Context; };
    s.put(grid);
    s.on_multi_tap([](unsigned) {});
    auto feed = [&](Input phase, float x, std::uint64_t id=1, Device device=Device::Touch) {
        Event e{phase, device, id};
        e.position = {x, 50};
        s.dispatch(e);
    };
    auto tip = [&] {
        s.tick(std::chrono::steady_clock::now() + std::chrono::seconds(1));
        s.invalidate();
        for (auto& d : s.paint().draws)
            if (d.text == grid.tip) return true;
        return false;
    };
    feed(Input::Move, 40, 2, Device::Mouse);
    check(tip(), "mouse hover lost tooltip");
    feed(Input::Down, 40);
    feed(Input::Move, 100);
    check(!tip() && !menus, "scrubbing raised a menu or tip");
    feed(Input::Up, 100);
    check(!s.contacts_active() && !tip(), "finger lift retained touch as a hovering pointer");
    feed(Input::Down, 60);
    feed(Input::Move, 65);
    s.cancel_context_press();
    check(!tip() && !menus && s.captured() == 1, "small deliberate scroll lost capture to long press");
    feed(Input::Up, 65);
    check(!s.contacts_active() && !tip(), "short drag did not finish");
    feed(Input::Down, 75);
    feed(Input::Cancel, 75);
    check(!tip() && !s.contacts_active(), "cancel retained touch hover");
    feed(Input::Down, 90);
    feed(Input::Down, 180, 3);
    feed(Input::Move, 112);
    feed(Input::Up, 112);
    feed(Input::Up, 180, 3);
    check(!tip() && !menus && !s.contacts_active(), "pinch left hover or capture");
    feed(Input::Down, 80);
    check(!tip() && menus == 1, "intentional stationary long press must only show context");
    feed(Input::Up, 80);
    check(!tip() && !s.contacts_active(), "finished long press produced tooltip");
    feed(Input::Move, 84, 2, Device::Mouse);
    check(tip(), "mouse after touch failed to re-enter");
}
void palm() {
    Scene s;
    s.resize(200, 140);
    unsigned cancelled = 0;
    Widget w{1, 0, Kind::Canvas, {0, 0, 200, 140}};
    w.on_event = [&](auto&, auto, const Event& e) {
        if (e.type == Input::Cancel)
            ++cancelled;
    };
    s.put(w);
    s.prefer_pen(true);
    s.on_multi_tap([](unsigned) { throw std::runtime_error("palm fired a gesture"); });
    auto feed = [&](Device device, Input input, unsigned id) {
        Event e{input, device, id};
        e.position = {50, 40};
        return s.dispatch(e);
    };
    feed(Device::Touch, Input::Down, 1);
    feed(Device::Pen, Input::Down, 2);
    check(cancelled == 1 && s.captured() == 1, "pen supersedes palm contact");
    feed(Device::Touch, Input::Up, 1);
    check(s.captured() == 1, "finger released the pen");
    feed(Device::Pen, Input::Up, 2);
    s.set_touch_enabled(false);
    check(!feed(Device::Touch, Input::Down, 3) && !s.captured(), "disabled touch");
    check(feed(Device::Pen, Input::Down, 2) && s.captured(), "disabled touch blocked pen");
    feed(Device::Pen, Input::Up, 2);
    s.set_touch_enabled(true);
    feed(Device::Touch, Input::Down, 5);
    s.set_touch_enabled(false);
    check(cancelled == 2 && !s.captured(), "touch-off cancels live touch");
}
void multi_tap() {
    Scene s;
    s.resize(300, 400);
    unsigned gestures = 0, down = 0, up = 0, cancel = 0;
    s.on_multi_tap([&](unsigned n) {
        check(n == 4, "gesture finger count");
        ++gestures;
    });
    Widget w{1, 0, Kind::Canvas, {0, 0, 300, 400}};
    w.on_event = [&](auto&, Id, const Event& e) {
        if (e.type == Input::Down)
            ++down;
        if (e.type == Input::Up)
            ++up;
        if (e.type == Input::Cancel)
            ++cancel;
    };
    s.put(w);
    auto tap = [&](Input input, unsigned id, float delta = 0) {
        Event e{input, Device::Touch, id};
        e.position = {50 + float(id) * 28 + delta, 80};
        s.dispatch(e);
    };
    tap(Input::Down, 1);
    tap(Input::Up, 1);
    check(down == 1 && up == 1 && !cancel, "single-finger contact");
    for (unsigned i = 0; i < 4; ++i)
        tap(Input::Down, i);
    for (unsigned i = 0; i < 4; ++i)
        tap(Input::Up, i);
    check(down == 2 && cancel == 1 && up == 1 && gestures == 1 && !s.captured(),
          "multi-touch cancels uncommitted stroke");
    for (unsigned i = 0; i < 4; ++i)
        tap(Input::Down, i);
    tap(Input::Move, 2, 60);
    for (unsigned i = 0; i < 4; ++i)
        tap(Input::Up, i);
    check(gestures == 1, "drag recognized as tap");
    tap(Input::Down, 1);
    s.dispatch({Input::WindowBlur});
    s.dispatch({Input::WindowFocus});
    tap(Input::Down, 2);
    tap(Input::Up, 2);
    check(up == 2 && gestures == 1, "focus loss clears touch group");
}
void repeated_pinch() {
    Scene s;
    s.resize(400, 400);
    s.put({1, 0, Kind::Canvas, {0, 0, 400, 400}});
    unsigned taps = 0, beginnings = 0, moves = 0;
    s.on_multi_tap([&](unsigned) { ++taps; });
    s.on_touch_gesture([&](const TouchGesture& g) {
        if (g.phase == Input::Down && ++beginnings == 2)
            check(g.start[0].x == 62 && g.start[1].x == 124, "incorrect regrip origin");
        if (g.phase == Input::Move)
            ++moves;
        return false;
    });
    auto finger = [&](Input phase, unsigned id, float x, unsigned ms) {
        Event e{phase, Device::Touch, id};
        e.position = {x, 160};
        e.time_ns = std::uint64_t(ms) * 1000000;
        s.dispatch(e);
    };
    finger(Input::Down, 1, 60, 10);
    finger(Input::Down, 2, 125, 30);
    finger(Input::Move, 2, 126, 40);
    finger(Input::Up, 2, 126, 55);
    finger(Input::Move, 1, 62, 65);
    finger(Input::Down, 2, 124, 78);
    finger(Input::Move, 2, 132, 92);
    finger(Input::Up, 2, 132, 97);
    finger(Input::Up, 1, 62, 100);
    check(beginnings == 2 && moves == 2 && !taps && !s.contacts_active(), "pinch did not resume after a regrip");
    finger(Input::Down, 2, 100, 200);
    finger(Input::Down, 3, 130, 201);
    finger(Input::Up, 3, 130, 800);
    finger(Input::Up, 2, 100, 810);
    check(!taps, "a long press delivered in one batch triggered undo");
    finger(Input::Down, 2, 100, 900);
    finger(Input::Down, 3, 130, 901);
    finger(Input::Cancel, 3, 130, 910);
    finger(Input::Up, 2, 100, 920);
    check(!taps && !s.contacts_active(), "palm rejection failed to cancel the tap");
    s.resize(400, 400, 77);
    Widget panel{2, 0, Kind::Canvas, {0, 0, 400, 400}};
    panel.surface = 77;
    s.put(panel);
    int changes = 0;
    s.on_touch_gesture([&](const TouchGesture& g) {
        check(g.surface == 77, "panel contacts were routed to the main window");
        ++changes;
        return true;
    });
    Event touch{Input::Down, Device::Touch, 11};
    touch.surface = 77;
    touch.position = {35, 90};
    s.dispatch(touch);
    finger(Input::Down, 12, 120, 1100);
    check(!changes, "contacts across two windows formed a pinch");
    touch.pointer = 12;
    touch.position.x += 30;
    s.dispatch(touch);
    s.release_surface(77);
    check(changes == 2 && !s.contacts_active(), "closing a detached panel left an active pinch");
}
void safe_menus() {
    Scene scene;
    scene.resize(400, 360);
    const Rect safe{43, 54, 321, 255};
    scene.set_popup_area(safe);
    scene.put({17, 0, Kind::Button, {46, 26, 54, 26}});
    std::vector<MenuItem> commands(15, MenuItem{"Entry", "run"});
    commands.front() = {"Tools", "", "", true, false, {{"Select", "select"}}};
    scene.context_menu(17, {46, 52}, commands, [](auto) {});
    auto bounded = [&] {
        const auto box = scene.popup_bounds();
        check(!box.empty() && box == box.clipped(safe), "menu crossed the system safe area");
    };
    bounded();
    Event key{Input::KeyDown, Device::Keyboard};
    key.key = Key::Right;
    scene.dispatch(key);
    bounded();
    key.key = Key::Left;
    scene.dispatch(key);
    bounded();
    scene.dismiss();
    Widget item{18, 0, Kind::Dropdown, {341, 261, 40, 33}};
    item.items = {"one", "two", "three", "four", "five", "six"};
    scene.put(std::move(item));
    Event press{Input::Down, Device::Touch, 2};
    press.position = {350, 275};
    scene.dispatch(press);
    press.type = Input::Up;
    scene.dispatch(press);
    bounded();
    scene.set_popup_area({10, 14, 340, 303});
    check(!scene.popup(), "old menu survived a change of insets");
}
void context_actions() {
    Scene s;
    s.resize(600,400);
    s.resize(240,135,70);
    std::string action;
    int cancelled=0;
    Widget w{21,0,Kind::Canvas,{0,0,240,135}};
    w.surface=70;
    w.context_menu=true;
    w.on_event=[&](auto& scene,Id id,const Event& e) {
        if(e.type==Input::Cancel)++cancelled;
        if(e.type!=Input::Context)return;
        scene.context_menu(id,e.position,{{"Unavailable","bad","",false},{},
                            {"Play","play"},{"More","","",true,false,{{"Settings","options"}}}},
                           [&](std::string_view value){
            check(!s.popup(),"callback retained menu");
            action=value;
        });
    };
    s.put(w);
    Event mouse{Input::Down,Device::Mouse,10};
    mouse.surface=70;
    mouse.position={228,130};
    mouse.button=3;
    s.dispatch(mouse);
    check(s.popup()==21&&!s.captured(),"right-click did not open menu");
    auto f=s.paint(1,70);
    bool found=false;
    for(const auto& d:f.draws)if(d.text=="Play"){
        check(d.rect==d.rect.clipped(f.viewport),"context item outside owner surface");
        found=true;
    }
    check(found,"missing context text");
    Event key{Input::KeyDown,Device::Keyboard};
    key.surface=70;
    for(auto value:{Key::Down,Key::Right,Key::Down,Key::Return}){key.key=value;s.dispatch(key);}
    check(action=="options"&&!s.popup(),"nested context action");
    s.resize(530, 300, 70);
    mouse.position = {36, 10};
    s.dispatch(mouse);
    auto parent = s.popup_bounds();
    auto move = mouse;
    move.type = Input::Move;
    move.button = 0;
    move.position = {parent.x + 35, parent.y + 105};
    s.dispatch(move);
    s.tick(std::chrono::steady_clock::now() + std::chrono::seconds(1));
    auto child = s.popup_bounds();
    check(child.x >= parent.x + parent.w - 1 && child.y == parent.y + 90, "submenu not anchored next to row");
    f = s.paint(1, 70);
    bool left = false, right = false;
    for (auto& d : f.draws) {
        left |= d.text == "More";
        right |= d.text == "Settings";
    }
    check(left && right, "submenu covered parent");
    move.position.y = parent.y + 75;
    s.dispatch(move);
    s.tick(std::chrono::steady_clock::now() + std::chrono::seconds(1));
    check(s.popup_bounds() == parent, "hover failed to restore parent");
    move.position.y = parent.y + 105;
    s.dispatch(move);
    s.tick(std::chrono::steady_clock::now() + std::chrono::seconds(1));
    mouse.button = 1;
    mouse.position = {child.x + 10, child.y + 15};
    action.clear();
    s.dispatch(mouse);
    check(action == "options" && !s.popup(), "reopened submenu lost action");
    s.resize(240, 135, 70);
    Event touch{Input::Down,Device::Touch,20};
    touch.surface=70;touch.position={10,8};
    s.dispatch(touch);
    s.tick(std::chrono::steady_clock::now()+std::chrono::seconds(1));
    check(cancelled==1&&s.popup()==21,"long press did not take over touch");
    touch.type=Input::Up;s.dispatch(touch);
    key.key=Key::Escape;s.dispatch(key);
    check(!s.popup()&&action=="options","escape executed an action");
    touch.type=Input::Down;s.dispatch(touch);
    touch.type=Input::Move;touch.position={140,90};s.dispatch(touch);
    s.tick(std::chrono::steady_clock::now()+std::chrono::seconds(1));
    check(!s.popup(),"scrub recognized as context press");
    s.release_surface(70);
}
void pen_tip_clicks() {
    Scene s;
    s.resize(240,180);
    std::vector<unsigned> edges;
    for(Id id : {1u,2u}) {
        Widget w{id,0,Kind::Canvas,{float((id-1)*120),0,120,180}};
        w.on_event=[&](auto&,auto,const auto& e) {
            if(e.type==Input::Down || e.type==Input::Up)edges.push_back(e.clicks);
        };
        s.put(std::move(w));
    }
    auto send=[&](Input phase,unsigned ms,float x,std::uint64_t pen=7){
        Event e{phase,Device::Pen,pen};
        e.time_ns=std::uint64_t(ms)*1000000;
        e.position={x,45};
        s.dispatch(e);
    };
    send(Input::Down,100,30);send(Input::Move,129,34);send(Input::Up,160,32);
    send(Input::Move,194,84);
    send(Input::Down,424,40);send(Input::Up,491,39);
    check(edges==std::vector<unsigned>({1,1,2,2}),"pen hover or small tip drift defeated a double click");
    edges.clear();
    send(Input::Down,520,38);send(Input::Move,545,68);send(Input::Up,565,39);
    send(Input::Down,650,38);send(Input::Up,685,37);
    send(Input::Down,707,38,10);send(Input::Up,750,38,10);
    send(Input::Down,810,118);send(Input::Up,850,118);
    send(Input::Down,880,122);send(Input::Up,900,122);
    send(Input::Down,1420,122);send(Input::Up,1435,122);
    s.dispatch({Input::WindowBlur});s.dispatch({Input::WindowFocus});
    send(Input::Down,1500,122);send(Input::Up,1520,122);
    check(edges==std::vector<unsigned>(14,1),"pen tap crossed drag, device, target, timeout or focus");
}
void image_plans() {
    // Exercise slot validation without submitting placeholder code to a GPU.
    static constexpr std::uint32_t data = 0;
    static const ImageKernel kernel{&data, sizeof(data)};
    ImagePlan plan;
    plan.inputs = {std::make_shared<Image>(13, 5), std::make_shared<Image>(13, 5)};
    plan.steps = {{&kernel, 0, 0, 1, 2, {13, 5, 0, 0}}, {&kernel, 2, 0, 1, 3, {13, 5, 0, 0}}};
    auto result = std::make_shared<Image>(plan);
    check(result->width == 13 && result->height == 5 && result->compute && result->rgba.empty(),
          "device picture must not allocate a host output");
    auto invalid = [&](auto mutate) {
        auto copy = plan;
        mutate(copy);
        try {
            Image picture{std::move(copy)};
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error("accepted an invalid image dependency");
    };
    invalid([](ImagePlan& p) { p.steps[0].source = 3; });
    invalid([](ImagePlan& p) { p.steps[1].output = 2; });
    invalid([](ImagePlan& p) { p.steps[1].mask = 2; });
    invalid([](ImagePlan& p) { p.steps[0].output = 0; });
    invalid([](ImagePlan& p) { p.steps[0].uniforms.pop_back(); });
    invalid([](ImagePlan& p) { p.inputs[1] = std::make_shared<Image>(5, 13); });
    invalid([&](ImagePlan& p) { p.inputs[1] = result; });
    plan.inputs[0] = result;
    auto combined = std::make_shared<Image>(plan);
    check(combined->compute->inputs[0] == result, "prefix identity changed");
    invalid([&](ImagePlan& p) { p.inputs[0] = combined; });
}
void nested_glass() {
    Frame f;
    f.viewport = {0, 0, 100, 80};
    f.scale = 1;
    Painter paint{f, f.viewport};
    auto accent = Color::rgb(0x34ab77);
    paint.control(f.viewport, accent, 6);
    check(f.draws.back().kind == Primitive::Box && f.draws.back().fill == accent, "plain control fallback");
    auto& material = f.panel_glass.emplace();
    material.tint = Color::rgb(0x202331, .25f);
    material.optics.control_blur = 4;
    material.optics.control_opacity = .5f;
    paint.control(f.viewport, accent, 6);
    auto& normal = f.draws.back();
    check(normal.control_glass && normal.fill.a == .5f && normal.fill.r == material.tint.r &&
              normal.glass.frost == material.optics.frost + 4,
          "nested material must use its own opacity and add blur");
    paint.control(f.viewport, accent, 6, true);
    const auto& selection = f.draws.back();
    check(selection.control_glass && selection.fill.r == accent.r && selection.fill.a > .899f &&
              selection.fill.a < .901f,
          "selected control must keep the accent and increase opacity");
}
int main() {
    image_plans();
    nested_glass();
    pen_tip_clicks();
    multi_tap();
    repeated_pinch();
    palm();
    swipe_choices();
    modal_canvas_zoom();
    touch_scroll();
    touch_release();
    scrolling();
    scroll_during_drag();
    context_actions();
    safe_menus();
    Scene s;
    s.resize(480, 280);
    const std::array<float, 3> tracks{40, -1, -2};
    const auto bands = split({0, 0, 350, 40}, Axis::Horizontal, 5, tracks);
    check(bands[1].w == 100 && bands[2].w == 200, "weighted layout");
    s.put({1, 0, Kind::Panel, {30, 10, 140, 200}});
    int fired = 0, cancelled = 0;
    Widget b{2, 1, Kind::Button, {10, 10, 80, 32}};
    b.text = "Apply";
    b.tip = "Save";
    b.on_event = [&](Scene&, Id, const Event& e) {
        if (e.type == Input::Action)
            ++fired;
        if (e.type == Input::Cancel)
            ++cancelled;
    };
    s.put(b);
    s.put({3, 0, Kind::Panel, {0, 0, 70, 80}, 1});
    check(s.hit({42, 23}) == 3, "stacking order");
    s.remove(3);
    check(s.hit({42, 23}) == 2 && s.bounds(2) == Rect{40, 20, 80, 32}, "panel-local coordinates");
    s.paint();
    s.invalidate(2, {60, 0, 40, 10});
    auto f = s.paint();
    check(f.damage == std::vector<Rect>{{100, 20, 20, 10}}, "component-local invalidation clips at edge");
    Event e{Input::Down, Device::Pen, 8};
    e.position = {65, 29};
    e.pressure = .125f;
    s.dispatch(e);
    check(s.captured() == 2 && s.focused() == 2, "pen focus and capture");
    auto other = e;
    other.type = Input::Up;
    other.pointer = 9;
    s.dispatch(other);
    check(!fired && s.captured() == 2, "other pointer ignored");
    e.type = Input::Up;
    s.dispatch(e);
    check(fired == 1 && s.captured() == 0, "release action");
    e.type = Input::Down;
    s.dispatch(e);
    s.dispatch({Input::WindowBlur});
    check(cancelled == 1 && !s.focused() && !s.captured(), "blur cancels");
    s.dispatch({Input::WindowFocus});
    s.dispatch(e);
    other.type = Input::Cancel;
    s.dispatch(other);
    check(s.captured() == 2, "a different pointer cannot cancel a pen press");
    s.cancel_capture();
    check(cancelled == 2 && s.captured() == 0 && s.focused() == 2, "host cancel should preserve keyboard focus");
    e.type = Input::Up;
    s.dispatch(e);
    check(fired == 1, "release activated a canceled button");
    s.put({4, 0, Kind::Modal, {190, 10, 200, 200}});
    s.put({5, 4, Kind::TextField, {10, 10, 160, 32}});
    check(s.hit({42, 23}) == 4, "modal blocks background");
    Event tab{Input::KeyDown};
    tab.key = Key::Tab;
    s.dispatch(tab);
    check(s.focused() == 5, "focus trapped inside modal");
    Event txt{Input::Text};
    txt.text = "蓝色";
    s.dispatch(txt);
    tab.key = Key::Backspace;
    s.dispatch(tab);
    check(s.get(5).text == "蓝", "UTF-8 delete");
    tab.key = Key::Home;
    s.dispatch(tab);
    txt.text = "中";
    s.dispatch(txt);
    check(s.get(5).text == "中蓝", "insert before non-ASCII text");
    tab.key = Key::Delete;
    s.dispatch(tab);
    check(s.get(5).text == "中", "delete next UTF-8 code point");
    tab.key = Key('A');
    tab.modifiers = Command;
    s.dispatch(tab);
    txt.text = "15";
    s.dispatch(txt);
    check(s.get(5).text == "15", "select all and replace");
    tab.key = Key::Left;
    tab.modifiers = 0;
    s.dispatch(tab);
    txt.text = "2";
    s.dispatch(txt);
    check(s.get(5).text == "125", "caret moves by code point");
    s.remove(4);
    check(!s.focused() && !s.contains(5), "remove modal subtree");
    Widget combo{6, 1, Kind::Dropdown, {8, 60, 100, 32}};
    combo.items = {"One", "Two"};
    s.put(combo);
    s.focus(6);
    tab.key = Key::Return;
    s.dispatch(tab);
    check(s.popup() == 6, "popup opened");
    tab.key = Key::Down;
    s.dispatch(tab);
    tab.key = Key::Return;
    s.dispatch(tab);
    check(!s.popup() && s.get(6).value == 1, "popup committed");
    s.put({7, 1, Kind::Slider, {8, 108, 100, 24}});
    s.focus(7);
    tab.key = Key::End;
    s.dispatch(tab);
    check(s.get(7).value == 1, "slider keyboard");
    s.set_enabled(1, false);
    check(!s.focused() && s.hit({42, 23}) != 2, "disabled subtree");
    s.set_enabled(1, true);
    e.type = Input::Move;
    s.dispatch(e);
    s.tick(std::chrono::steady_clock::now() + std::chrono::seconds(1));
    auto tips = s.paint();
    bool found = false;
    for (auto& d : tips.draws)
        found |= d.text == "Save";
    check(found, "tooltip");
    b.on_event = [](Scene& ui, Id id, const Event& e) {
        if (e.type == Input::Action)
            ui.remove(id);
    };
    s.put(b);
    e.type = Input::Down;
    s.dispatch(e);
    e.type = Input::Up;
    s.dispatch(e);
    check(!s.contains(2) && !s.captured(), "self removal");
    b.on_event = [&](Scene& ui, Id id, const Event& e) {
        if (e.type == Input::Blur)
            ui.focus(id);
        if (e.type == Input::Up) {
            ui.remove(id);
            Widget fresh{2, 1, Kind::Button, {10, 10, 80, 32}};
            fresh.on_event = [&](Scene&, Id, const Event& ev) {
                if (ev.type == Input::Action)
                    ++fired;
            };
            ui.put(fresh);
        }
    };
    s.put(b);
    e.device = Device::Mouse;
    e.type = Input::Down;
    e.button = 1;
    s.dispatch(e);
    e.type = Input::Up;
    e.button = 3;
    s.dispatch(e);
    check(s.mouse_captured(), "other mouse button does not release capture");
    e.button = 1;
    s.dispatch(e);
    check(!s.focused() && s.contains(2) && fired == 1, "no activation of replacement control");
    Scene workspace;
    workspace.resize(640,480);
    workspace.resize(180,200,31);
    workspace.put({1,0,Kind::Button,{0,0,150,90}});
    Widget floating{2,0,Kind::Panel,{0,0,180,200}};
    floating.surface=31;
    workspace.put(floating);
    Widget row{3,2,Kind::Button,{2,2,150,30}};
    int actions{};
    row.on_event=[&](auto&,Id,const Event& e){ if(e.type==Input::Action)++actions; };
    workspace.put(row);
    (void)workspace.paint();
    (void)workspace.paint(2,31);
    check(workspace.hit({15,15})==1 && workspace.hit({15,15},31)==3, "surface-local panel pick");
    Event press{Input::Down,Device::Mouse,1};
    press.surface=31;
    press.position={15,15};
    press.button=1;
    workspace.dispatch(press);
    press.type=Input::Up;
    workspace.dispatch(press);
    check(actions==1 && workspace.surface_of(workspace.focused())==31 && !workspace.dirty() &&
          workspace.dirty(31),"independent window dispatch and damage");
    Widget popover{4, 0, Kind::Modal, {50, 70, 110, 100}};
    popover.surface = 31;
    popover.plain = true;
    int dismissed = 0;
    popover.on_event = [&](auto&, Id, const Event& e) { if (e.type == Input::Dismiss) ++dismissed; };
    workspace.put(popover);
    auto preview = workspace.paint(1, 31);
    auto dimmed = [](const Frame& frame) {
        for (const auto& d : frame.draws)
            if (d.rect == frame.viewport && d.fill.a > 0 && d.fill.a < 1)
                return true;
        return false;
    };
    check(!dimmed(preview) && workspace.hit({15,15},31)==4, "popover darkened or passed through to artwork");
    press.type = Input::Down;
    press.surface = 0;
    workspace.dispatch(press);
    check(dismissed == 1 && !workspace.captured(), "remote press did not dismiss a popover cleanly");
    popover.plain = false;
    workspace.put(popover);
    workspace.dispatch(press);
    check(dismissed == 1 && dimmed(workspace.paint(1,31)), "ordinary modal lost its shield");
    workspace.remove(4);
    workspace.release_surface(31);
    check(!workspace.contains(2) && !workspace.contains(3) && workspace.contains(1) && !workspace.focused(),
          "closing floating surface leaked focus or removed main control");
    Scene backdrop;
    backdrop.resize(640, 480);
    Widget fixed{1, 0, Kind::Panel, {0, 0, 155, 480}};
    fixed.translucent = fixed.glass_on_background = true;
    backdrop.put(fixed);
    backdrop.put({2, 0, Kind::Canvas, {156, 0, 484, 480}});
    (void)backdrop.paint();
    backdrop.invalidate(2, {0, 40, 10, 15});
    for (auto area : backdrop.paint().damage)
        check(area.x >= 156, "fixed panel requested unrelated canvas pixels");
    backdrop.put({3, 0, Kind::Modal, {160, 30, 140, 240}});
    check(backdrop.modal() == 3 && backdrop.hit({10, 10}) == 3, "added modal did not replace the hit-test order");
    backdrop.set_visible(3, false);
    check(!backdrop.modal() && backdrop.hit({10, 10}) == 1, "hidden modal retained cached hit-test priority");
    Scene paper;
    paper.resize(600, 420);
    Widget art{10, 0, Kind::Canvas, {120, 30, 320, 310}, -2};
    art.paint_extent = {0, 0, 600, 400};
    art.paint = [](Painter& p, Rect) { p.box({15, 10, 510, 280}, Color::rgb(0x38ca50)); };
    art.local_contact_damage = true;
    art.on_event = [](Scene& s, Id id, const Event& e) {
        if (e.type == Input::Down || e.type == Input::Up)
            s.invalidate(id, {24, 30, 9, 6});
    };
    paper.put(art);
    paper.put({11, 0, Kind::Button, {12, 45, 65, 30}});
    check(paper.hit({30, 55}) == 11 && !paper.hit({90, 110}) && paper.hit({180, 76}) == 10,
          "paint extent stole input from the panel");
    (void)paper.paint();
    Event penContact{Input::Down, Device::Pen, 95};
    penContact.position = {148, 63};
    for (auto type : {Input::Down, Input::Up}) {
        penContact.type = type;
        paper.dispatch(penContact);
        check(paper.paint().damage == std::vector<Rect>{{144, 60, 9, 6}},
              "pen capture dirtied the whole artwork instead of its changed pixels");
    }
    paper.invalidate(10, {-100, 12, 30, 16});
    auto partial = paper.paint();
    check(std::ranges::any_of(
              partial.draws, [](const auto& d) { return d.fill == Color::rgb(0x38ca50) && d.clip.contains({28, 50}); }),
          "damage on the extended side of the canvas was clipped away");
    paper.invalidate(10);
    check(paper.paint().damage == std::vector<Rect>{{0, 0, 600, 400}}, "stale paper after panning");
    Scene panes;
    panes.resize(1200, 800);
    panes.put({1, 0, Kind::Canvas, {0, 0, 1200, 800}});
    Widget lens{2, 0, Kind::Panel, {245.1f, 4, 440.4f, 591.7f}};
    lens.translucent = true;
    panes.put(lens);
    panes.paint(2);
    panes.invalidate(1, {704, 210, 8, 8});
    check(panes.paint(2).damage == std::vector<Rect>{{704, 210, 8, 8}},
          "a fractional panel pulled unrelated ink into its backdrop");
    panes.invalidate(1, {678, 210, 8, 8});
    check(panes.paint(2).damage.at(0).contains({250, 120}), "ink behind a panel did not update the lens");
    std::cout << "Scene input, layout, popup, modal and dirty regions passed\n";
}

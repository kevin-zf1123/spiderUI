#include <spiderui/switch.hpp>
#include <chrono>
#include <stdexcept>
#include <iostream>
#include <cmath>

using namespace spiderui;
using namespace std::chrono_literals;
namespace {
void check(bool pass,const char* text) {if(!pass)throw std::runtime_error(text);}
void input(Device device) {
    Switch button;
    Rect b{10,15,60,32};
    auto now=Switch::Time{}+1s;
    auto at=[&](Input what,float x,float y=31.f){
        Event e{what,device};
        e.position={x,y};
        return button.input(e,b,now);
    };
    button.configure(2,0,Switch::Style::Toggle);
    const auto before=button.geometry(b);
    check(before.thumb.w>before.thumb.h,"resting toggle has no horizontal thumb");
    Frame idle;
    Painter idle_painter(idle,b);
    Glass optics;
    button.paint(idle_painter,b,palette(Theme::Light),&optics);
    check(std::ranges::none_of(idle.draws,[](auto& d){return d.kind==Primitive::Glass;}),
          "idle binary switches must not depend on the backdrop");
    check(!at(Input::Down,24),"down changed value");
    now+=40ms;
    check(button.advance(now) && button.geometry(b).thumb.h>before.thumb.h,"no pressure expansion");
    Frame held;
    Painter held_painter(held,b);
    button.paint(held_painter,b,palette(Theme::Light),&optics);
    auto held_thumb=std::ranges::find(held.draws,Primitive::Glass,&Draw::kind);
    check(held_thumb!=held.draws.end() && held_thumb->fill.a<.5f && held_thumb->rect.w>before.thumb.w && b==b.united(held_thumb->rect),
          "held lens must grow, reveal the underlying rail and remain hittable");
    check(!at(Input::Move,40) && button.position()>.3f && button.position()<.8f,"drag did not track");
    check(at(Input::Up,56)==1,"release did not settle");
    button.configure(2,1,Switch::Style::Toggle);
    now+=300ms;button.advance(now);
    check(!button.moving() && button.geometry(b).thumb.x>before.thumb.x &&
          button.geometry(b).thumb.h==before.thumb.h,"toggle did not contract");
    at(Input::Down,57);at(Input::Move,23);at(Input::Cancel,23);
    now+=300ms;button.advance(now);
    check(button.position()==1 && !button.moving(),"cancelled switch failed to spring back");
    at(Input::Down,18);
    check(at(Input::Up,18)==0,"tap failed");
    button.configure(2,0,Switch::Style::Toggle);
    now+=18ms;button.advance(now);
    check(button.position()>0 && button.position()<1 && button.expansion()>0,"quick tap skipped transition");
    b={40,62,360,38};
    button.configure(4,1,Switch::Style::Segments);
    at(Input::Down,178,75); at(Input::Move,320,75);
    check(button.position()>2 && button.position()<3,"segment drag snapped prematurely");
    check(at(Input::Up,365,75)==3,"wrong dragged segment");
    button.configure(4,3,Switch::Style::Segments);
    at(Input::Down,92,76);
    check(at(Input::Up,92,76)==0,"wrong tapped segment");
    button.configure(4,0,Switch::Style::Segments,true);
    now+=25ms;button.advance(now);
    check(button.position()==0 && button.expansion()==0 && !button.moving(),"reduced motion");
    Frame output;
    Rect screen{0,0,512,128};
    Painter p(output,screen);
    Glass lens;
    button.paint(p,b,palette(Theme::Dark),&lens);
    check(output.draws.size()>=3,"glass switch is missing its track or handle");
}
}
int main() try {
    for(auto device:{Device::Touch,Device::Pen,Device::Mouse})input(device);
    return 0;
}catch(const std::exception& ex){std::cerr<<ex.what()<<'\n';return 1;}

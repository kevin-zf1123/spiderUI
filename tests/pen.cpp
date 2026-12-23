#include "../src/pen.hpp"
#include <stdexcept>
using namespace spiderui;
int main() {
    {
        detail::StylusButtons buttons;
        Event press{Input::PenButton, Device::Pen, 5, 100000000};
        press.pressed = true;
        press.button = 1;
        if (buttons.gesture(press) || buttons.gesture(press))
            throw std::runtime_error("a single held stylus button switched tools");
        press.pressed = false;
        buttons.gesture(press);
        press.time_ns += 150000000;
        press.pressed = true;
        if (buttons.gesture(press) != std::optional(false))
            throw std::runtime_error("stylus double click was lost");
        press.button = 2;
        if (buttons.gesture(press) != std::optional(true))
            throw std::runtime_error("secondary stylus button did not request the palette");
        press.button = 1;
        buttons.gesture(press);
        buttons.gesture({Input::WindowBlur});
        if (buttons.gesture(press))
            throw std::runtime_error("stylus clicks crossed a change of focus");
    }
    if (!SDL_GetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH) && !SDL_GetHint("SDL_MAC_MOUSE_FOCUS_CLICKTHROUGH")) {
        {
            detail::WorkspaceClicks clicks;
            clicks.update(true);
            if (!SDL_GetHintBoolean(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, false))
                throw std::runtime_error("switching panels consumed the first click");
            clicks.update(false);
            if (SDL_GetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH))
                throw std::runtime_error("external activation could paint the document");
            clicks.update(true);
        }
        if (SDL_GetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH))
            throw std::runtime_error("click policy leaked after closing the workspace");
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "0");
        {
            detail::WorkspaceClicks clicks;
            clicks.update(true);
            if (SDL_GetHintBoolean(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, true))
                throw std::runtime_error("overrode host click policy");
        }
        SDL_ResetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH);
    }
    detail::ButtonLocation location;
    Event native{Input::Down, Device::Mouse};
    native.surface = 3;
    native.button = SDL_BUTTON_LEFT;
    native.position = {177, 49};
    auto edge = native;
    edge.position = {4, 120};
    location.remember(native);
    location.apply(edge);
    if (edge.position != native.position)
        throw std::runtime_error("button used an earlier mouse position");
    edge.position = {};
    location.apply(edge);
    if (edge.position != Point{})
        throw std::runtime_error("consumed a button position twice");
    location.remember(native);
    edge.surface = 4;
    location.apply(edge);
    if (edge.position != Point{})
        throw std::runtime_error("a click escaped to another window");
    edge.surface = 3;
    edge.type = Input::Up;
    location.remember(native);
    location.apply(edge);
    if (edge.position != Point{})
        throw std::runtime_error("a release reused a press position");
    native.type = Input::Up;
    native.modifiers = Control;
    edge.button = SDL_BUTTON_RIGHT;
    location.remember(native);
    location.apply(edge);
    if (edge.position != native.position)
        throw std::runtime_error("Control-click release and down were split");
    location.reset();
    native.type = Input::Down;
    native.modifiers = 0;
    location.remember(native);
    auto up = native;
    up.type = Input::Up;
    up.position.x += 30;
    location.remember(up);
    edge.type = Input::Down;
    edge.button = SDL_BUTTON_LEFT;
    edge.position = {};
    location.apply(edge);
    if (edge.position != native.position)
        throw std::runtime_error("mouse up replaced the queued down position");
    edge.type = Input::Up;
    location.apply(edge);
    if (edge.position != up.position)
        throw std::runtime_error("mouse up lost its independent native position");
    location.remember(native);
    location.reset();
    edge.type = Input::Down;
    location.apply(edge);
    if (edge.position != up.position)
        throw std::runtime_error("activation click outlived the event pump");
    detail::WheelAnchor anchor;
    Event move{Input::Move, Device::Mouse};
    move.position = {15, 35};
    anchor.update(move);
    Event pen{Input::Move, Device::Pen, 17};
    pen.position = {369, 412};
    anchor.update(pen);
    Event first{Input::Wheel, Device::Mouse};
    first.wheel.y = 1;
    first.position = move.position;
    anchor.update(first);
    if (first.position.x != 369 || first.position.y != 412 || first.wheel.y != 1)
        throw std::runtime_error("wheel followed stale mouse after tablet hover");
    anchor.update(move);
    first.position = move.position;
    anchor.update(first);
    if (first.position.x != 15)
        throw std::runtime_error("physical mouse no longer owns wheel position");
    anchor.update(pen);
    pen.type = Input::ProximityOut;
    anchor.update(pen);
    anchor.update(first);
    if (first.position.x != 15)
        throw std::runtime_error("wheel followed a pen that had left range");
    detail::PenPackets input;
    std::vector<Event> events;
    const auto out = [&](Event e) { events.push_back(e); };
    const auto feed = [&](SDL_Event e) { input.feed(e, 2, Shift, out); };
    SDL_Event e{};
    input.delivery(7, 1, out);
    e.ptouch.type = SDL_EVENT_PEN_DOWN;
    e.ptouch.which = 7;
    e.ptouch.timestamp = 81;
    e.ptouch.down = true;
    feed(e);
    e = {};
    e.pmotion.type = SDL_EVENT_PEN_MOTION;
    e.pmotion.which = 7;
    e.pmotion.timestamp = 81;
    e.pmotion.x = 23;
    e.pmotion.y = 41;
    feed(e);
    e = {};
    e.pbutton.type = SDL_EVENT_PEN_BUTTON_DOWN;
    e.pbutton.which = 7;
    e.pbutton.timestamp = 81;
    e.pbutton.button = 2;
    e.pbutton.down = true;
    feed(e);
    e = {};
    e.paxis.type = SDL_EVENT_PEN_AXIS;
    e.paxis.which = 7;
    e.paxis.timestamp = 81;
    e.paxis.axis = SDL_PEN_AXIS_PRESSURE;
    e.paxis.value = .25f;
    feed(e);
    e.paxis.axis = SDL_PEN_AXIS_XTILT;
    e.paxis.value = -32;
    feed(e);
    e = {};
    e.pmotion.type = SDL_EVENT_PEN_MOTION;
    e.pmotion.which = 7;
    input.delivery(7, 3, out);
    e.pmotion.timestamp = 82;
    e.pmotion.x = 40;
    feed(e);
    e = {};
    e.ptouch.type = SDL_EVENT_PEN_UP;
    e.ptouch.which = 7;
    e.ptouch.timestamp = 83;
    feed(e);
    e = {};
    e.pmotion.type = SDL_EVENT_PEN_MOTION;
    e.pmotion.which = 7;
    e.pmotion.timestamp = 83;
    e.pmotion.x = 42;
    feed(e);
    input.flush(out);
    if (events.size() != 4 || events[0].type != Input::Down || events[0].pressure != .25f ||
        events[0].tilt_x != -32 || events[0].position.x != 46 || events[0].position.y != 82 ||
        events[0].modifiers != Shift || events[1].type != Input::PenButton || !events[1].pressed ||
        events[1].button != 2 || events[2].type != Input::Move || events[2].pressure != .25f ||
        events[2].time_ns != 82 || events[3].type != Input::Up || events[3].position.x != 84)
        throw std::runtime_error("pen sample order");
    if (events[0].pen_samples != 1 || events[0].pen_batches != 1 || events[2].pen_samples != 3 ||
        events[2].pen_batches != 1 || events[3].pen_samples || events[3].pen_batches)
        throw std::runtime_error("provider sample counts leaked across axes and contact edges");
    input.delivery(7, 2, out);
    input.delivery(7, 4, out);
    e.pmotion.timestamp = SDL_GetTicksNS();
    const auto oldest = e.pmotion.timestamp;
    feed(e);
    SDL_Delay(1);
    const auto min_age = double(SDL_GetTicksNS() - oldest) / 1e6;
    input.flush(out);
    if (events.back().pen_samples != 6 || events.back().pen_batches != 2)
        throw std::runtime_error("stationary provider samples or batch boundaries disappeared");
    if (!oldest || events.back().input_age_ms < min_age || events.back().pen_packet)
        throw std::runtime_error("SDL packet lost its delivery age or claimed hardware sequence data");
    e.pmotion.timestamp = 0;
    feed(e);
    input.flush(out);
    if (events.back().input_age_ms)
        throw std::runtime_error("untimed motion inherited an earlier event age");
    auto erase_stroke=[&](bool inverted,unsigned mask) {
        events.clear();
        SDL_Event pen{};
        pen.ptouch.type=SDL_EVENT_PEN_DOWN;
        pen.ptouch.which=11;
        pen.ptouch.timestamp=800;
        pen.ptouch.down=true;
        pen.ptouch.eraser=inverted;
        pen.ptouch.pen_state=SDL_PEN_INPUT_DOWN | mask;
        feed(pen);
        pen={};
        pen.paxis.type=SDL_EVENT_PEN_AXIS;
        pen.paxis.which=11;
        pen.paxis.timestamp=801;
        pen.paxis.pen_state=SDL_PEN_INPUT_DOWN;
        pen.paxis.axis=SDL_PEN_AXIS_ROTATION;
        pen.paxis.value=87.5f;
        feed(pen);
        pen={};
        pen.ptouch.type=SDL_EVENT_PEN_UP;
        pen.ptouch.which=11;
        pen.ptouch.timestamp=802;
        feed(pen);
        pen={};
        pen.pmotion.type=SDL_EVENT_PEN_MOTION;
        pen.pmotion.which=11;
        pen.pmotion.timestamp=803;
        feed(pen);
        input.flush(out);
        if (events.size()!=4 || events[0].device!=Device::Eraser || events[1].device!=Device::Eraser ||
            !events[1].pen_rotation || events[1].rotation!=87.5f || events[2].device!=Device::Eraser ||
            events[2].type!=Input::Up || events[3].device!=Device::Pen)
            throw std::runtime_error("eraser transition ended early, remained latched or lost barrel rotation");
    };
    erase_stroke(true,0);
    erase_stroke(false,SDL_PEN_INPUT_ERASER_TIP);
#ifdef _WIN32
    erase_stroke(false,SDL_PEN_INPUT_BUTTON_2);
#endif
}

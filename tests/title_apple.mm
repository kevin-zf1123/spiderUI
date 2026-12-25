#include <spiderui/window.hpp>
#include "../src/pen.hpp"
#include "../src/input_apple.hpp"
#import <AppKit/AppKit.h>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace spiderui;
namespace {
void activation() {
    detail::ActivationContact contact;
    if (!contact.ignore(10., false, true, true))
        throw std::runtime_error("activation tip became a stroke");
    contact.foreground(10.1, true);
    if (!contact.ignore(10.2, true, false, true) || !contact.ignore(10.3, true, false, false) ||
        contact.ignore(10.4, true, true, true))
        throw std::runtime_error("activation leaked a drag or blocked a later tip");
    contact.foreground(20., false);
    if (!contact.ignore(19.99, true, true, true) || !contact.ignore(20.05, true, false, false) ||
        contact.ignore(20.15, true, true, true))
        throw std::runtime_error("out-of-order activation click drew on the canvas");
    contact.foreground(30., false);
    if (contact.ignore(30.01, true, true, true))
        throw std::runtime_error("keyboard activation swallowed first deliberate contact");
    // A tablet can send its down edge while the global mouse mask is still zero.
    if (!contact.ignore(40., false, true, true))
        throw std::runtime_error("inactive tablet down reached the canvas");
    contact.foreground(40.01, false);
    if (!contact.ignore(40.02, true, false, true) || !contact.ignore(40.03, true, false, false) ||
        contact.ignore(40.04, true, true, true))
        throw std::runtime_error("the mouse mask split a tablet activation into two contacts");
}
void verify(Theme theme) {
    NSWindow* host = nil;
    for (NSWindow* w in NSApp.windows)
        if ([w.title isEqualToString:@"UI palette test"]) host = w;
    if (!host || !host.titlebarAppearsTransparent || !(host.styleMask & NSWindowStyleMaskTitled) ||
        ![host standardWindowButton:NSWindowCloseButton])
        throw std::runtime_error("Missing themed system title");
    if (@available(macOS 11.0,*)) {
        if (!host.toolbar || host.titlebarSeparatorStyle != NSTitlebarSeparatorStyleNone)
            throw std::runtime_error("Broken native title toolbar");
    }
    const auto colors = palette(theme);
    auto* bg = [host.backgroundColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    auto byte = [](double x) { return std::lround(x*255); };
    if (!bg || byte(bg.redComponent) != byte(colors.background.r) ||
        byte(bg.greenComponent) != byte(colors.background.g) || byte(bg.blueComponent) != byte(colors.background.b))
        throw std::runtime_error("Window background and Scene theme differ");
    if (!SDL_GetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH) && !SDL_GetHint("SDL_MAC_MOUSE_FOCUS_CLICKTHROUGH")) {
        detail::WorkspaceClicks clicks;
        auto* view = host.contentView;
        if ([view acceptsFirstMouse:nil]) throw std::runtime_error("unexpected external activation policy");
        clicks.update(true);
        if (![view acceptsFirstMouse:nil]) throw std::runtime_error("first panel drag lost to activation");
        clicks.update(false);
        if ([view acceptsFirstMouse:nil]) throw std::runtime_error("background click would paint");
    }
}
}
void client_frame() {
    WindowOptions options;
    options.title = "Client corners";
    options.width = 650;
    options.height = 386;
    options.hidden = options.client_frame = options.low_latency = true;
    int frames = 0;
    Callbacks cb;
    cb.presented = [&](Window& win, const Frame&) {
        NSWindow* host = nil;
        for (NSWindow* w in NSApp.windows)
            if ([w.title isEqualToString:@"Client corners"])
                host = w;
        const auto native = NSWindowStyleMaskTitled | NSWindowStyleMaskFullSizeContentView;
        if (!host || (host.styleMask & native) != native || !host.titlebarAppearsTransparent ||
            host.titleVisibility != NSWindowTitleHidden)
            throw std::runtime_error("client frame missing native AppKit window contour");
        auto* view = host.contentView;
        if (!view || !NSEqualSizes(view.bounds.size, host.frame.size) || NSWidth(view.bounds) < 640)
            throw std::runtime_error("native frame consumed part of the drawing surface");
        for (auto button : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton})
            if (auto* control = [host standardWindowButton:button]; control && !control.hidden)
                throw std::runtime_error("a native button covered the client controls");
        auto* root = view.superview;
        for (CGFloat x : {24., 50., 110., 320.}) {
            auto point = NSMakePoint(x, view.flipped ? 18. : NSHeight(view.bounds) - 18.);
            auto* target = [root hitTest:[view convertPoint:point toView:root.superview]];
            if (target != view && ![target isDescendantOf:view])
                throw std::runtime_error("native titlebar intercepted the client header");
        }
        if (++frames == 1) {
            win.show_decorations(false);
            win.scene().set_theme(Theme::Light);
            win.scene().invalidate();
        } else if (frames == 2) {
            // Exercise the windowed style reset performed by SDL on return
            // from a full-screen Space, without changing the user's desktop.
            int count{};
            auto** windows = SDL_GetWindows(&count);
            SDL_Window* client = nullptr;
            for (int i = 0; i < count; ++i)
                if (SDL_GetPointerProperty(SDL_GetWindowProperties(windows[i]), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER,
                                           nullptr) == (__bridge void*)host)
                    client = windows[i];
            SDL_free(windows);
            if (!client || !SDL_SetWindowBordered(client, true) || !SDL_SetWindowBordered(client, false))
                throw std::runtime_error("could not reset the platform style");
            SDL_Event event{};
            event.type = SDL_EVENT_WINDOW_LEAVE_FULLSCREEN;
            event.window.windowID = SDL_GetWindowID(client);
            if (!SDL_PushEvent(&event))
                throw std::runtime_error("could not queue the windowed transition");
            win.scene().invalidate();
        } else
            win.close();
    };
    if (run(options, std::move(cb)) || frames != 3)
        throw std::runtime_error("client window did not draw both palettes");
}
int main() {
    @autoreleasepool {
        try {
            activation();
            WindowOptions options;
            options.title = "UI palette test";
            options.width = 560;
            options.height = 330;
            options.hidden = true;
            options.center_title = true;
            Callbacks cb;
            int phase=0;
            int pen_downs = 0;
            bool checked_focus = false;
            cb.start = [&](Window& win) {
                auto& scene = win.scene();
                Widget canvas{1, 0, Kind::Canvas, {0, 0, 540, 280}};
                canvas.on_event = [&](auto&, Id, const Event& event) {
                    if (event.type == Input::Down && event.device == Device::Pen)
                        ++pen_downs;
                };
                scene.put(std::move(canvas));
                const auto post = [](SDL_Event& packet) {
                    if (!SDL_PushEvent(&packet))
                        throw std::runtime_error("focus test could not enqueue a platform event");
                };
                SDL_Event e{};
                e.type = SDL_EVENT_WINDOW_FOCUS_LOST;
                post(e);
                e.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
                post(e);
                // AppKit sends the activating press to SDL so it can make this
                // window key, then the native monitor consumes drag and lift.
                e = {};
                e.type = SDL_EVENT_PEN_DOWN;
                e.ptouch.which = 5;
                e.ptouch.down = true;
                e.ptouch.pen_state = SDL_PEN_INPUT_DOWN;
                e.ptouch.x = 70;
                e.ptouch.y = 75;
                post(e);
            };
            cb.idle = [&](Window& win) {
                if (checked_focus)
                    return;
                auto& scene = win.scene();
                if (pen_downs || scene.contacts_active())
                    throw std::runtime_error("SDL captured the activating tablet press without its lift");
                Event tip{Input::Down, Device::Pen, 91};
                tip.position = {111, 122};
                tip.pressed = true;
                tip.button = 1;
                tip.pen_packet = 1;
                scene.dispatch(tip);
                tip.type = Input::Up;
                tip.pressed = false;
                ++tip.pen_packet;
                scene.dispatch(tip);
                if (pen_downs != 1 || scene.contacts_active())
                    throw std::runtime_error("next deliberate pen contact failed after activation");
                checked_focus = true;
            };
            cb.presented = [&](Window& win, const Frame&) {
                verify(win.scene().theme());
                switch (++phase) {
                case 1: win.scene().set_theme(Theme::Light); break;
                case 2:
                    win.show_decorations(false);
                    win.show_decorations(true);
                    win.scene().invalidate();
                    break;
                case 3: win.scene().set_theme(Theme::Dark); break;
                default: win.close();
                }
            };
            if (run(options,std::move(cb)) || phase!=4 || !checked_focus || pen_downs != 1) return 1;
            client_frame();
            std::cout<<"Title and client palettes match after theme and decoration switches\n";
            return 0;
        } catch (const std::exception& e) {
            std::cerr<<e.what()<<'\n';
            return 1;
        }
    }
}

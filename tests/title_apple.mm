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
            if (run(options,std::move(cb)) || phase!=4) return 1;
            std::cout<<"Title and client palettes match after theme and decoration switches\n";
            return 0;
        } catch (const std::exception& e) {
            std::cerr<<e.what()<<'\n';
            return 1;
        }
    }
}

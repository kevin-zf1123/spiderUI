#pragma once
#include "internal.hpp"
#ifdef __OBJC__
@class NSEvent;
#endif
namespace spiderui::detail {
#ifdef __OBJC__
void translate_scroll(NSEvent*, Event&);
#endif
// The event that activates the application can precede the key-window
// notification, while its dragged samples follow it. Keep a whole contact
// out of the drawing surface without ignoring a later deliberate press.
struct ActivationContact {
    double activated{};
    bool held{};
    void foreground(double now, bool pressed) {
        activated = now;
        // A tablet tip can already be down while AppKit's mouse mask is empty.
        // Only a lift or a later, distinct press ends that activation contact.
        held = held || pressed;
    }
    bool ignore(double time, bool active, bool first, bool down) {
        if (!active || (down && time > 0 && time <= activated))
            held = down;
        else if (first)
            held = false;
        if (!held)
            return false;
        held = down;
        return true;
    }
};
void panel_hint(SDL_Window*, Rect);
void apply_panel_material(SDL_Window*, bool enabled, Theme, const Glass&);
void configure_panel(SDL_Window*);
struct AppleInput {
    virtual ~AppleInput() = default;
    virtual void refresh_display() = 0;
    virtual bool frame_ready() = 0;
    virtual void delivered(Event&) const = 0;
    virtual bool set_cursor(Picture, Picture, int, int) = 0;
    virtual void reset() = 0;
};
std::shared_ptr<AppleInput> attach_input(SDL_Window*, std::function<bool(Event)>, std::function<void()> pencil_tap);
} // namespace spiderui::detail

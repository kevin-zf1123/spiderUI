#pragma once
#include "internal.hpp"
#ifdef __OBJC__
@class NSEvent;
#endif
namespace spiderui::detail {
#ifdef __OBJC__
void translate_scroll(NSEvent*, Event&);
#endif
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

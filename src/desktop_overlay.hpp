#pragma once
#include "internal.hpp"
namespace spiderui::detail {
// A drag image is owned by the dragging host, never by the panel being
// removed or reparented. It must not take keyboard focus or hit tests.
class DesktopOverlay {
    struct State;
    std::unique_ptr<State> state_;

public:
    DesktopOverlay();
    ~DesktopOverlay();
    void show(SDL_Window* owner, Rect client, float units);
};
// Synchronize client colors with the platform-owned title area without
// replacing resize, drag, traffic lights or system caption controls.
void theme_window(SDL_Window*, Theme);
#ifdef _WIN32
void panel_backdrop(SDL_Window*, bool enabled, Theme);
#endif
} // namespace spiderui::detail

#pragma once
#ifdef _WIN32
#include <SDL3/SDL.h>
#include <spiderui/tablet.hpp>
#include <memory>

namespace spiderui::detail {
// Attach to a window we own. The message carries identity only. SDL still
// delivers all positions, pressures, axes and button transitions.
std::shared_ptr<void> observe_tablets(SDL_Window* window);
bool tablet_source(const SDL_Event& e, TabletModel& model);
}
#endif

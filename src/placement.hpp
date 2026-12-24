#pragma once
#include <spiderui/placement.hpp>
#include <SDL3/SDL.h>

namespace spiderui::detail {
struct Monitor {
    Rect work;
    float scale{1};
    std::string name;
};
struct Borders {
    int top{},left{},bottom{},right{};
};
// The primary monitor is first. A compositor without desktop positions
// receives only a requested client size.
Rect restore_bounds(const WindowPlacement&,std::span<const Monitor>,Borders={});
SDL_Window* create_main_window(const WindowOptions&,const WindowPlacement*);
void remember_main_window(SDL_Window*,WindowPlacement&);
void protect_main_window(SDL_Window*);
} // namespace spiderui::detail

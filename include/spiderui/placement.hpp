#pragma once
#include "window.hpp"

namespace spiderui {
// Client bounds and monitor work area use SDL desktop coordinates. The scale
// maps logical points to those units, independently of the drawable density.
struct WindowPlacement {
    Rect bounds{},work_area{};
    std::string display;
    float content_scale{1};
    bool positioned{},maximized{};
    bool valid() const;
};

// Pass an empty value for the system default. On a normal return the caller
// receives the latest non-minimized windowed geometry. Only the main window
// participates. UIKit owns scene placement and leaves this argument alone.
int run(const WindowOptions&,Callbacks,WindowPlacement&);
} // namespace spiderui

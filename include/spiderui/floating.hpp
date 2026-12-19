#pragma once
#include "dock.hpp"
#include <map>
#include <optional>

namespace spiderui {
// An edge panel occupies a window-space rectangle. The home rectangle of
// another view is independent of any transient displacement around it.
struct PopoverPlacement {
    Rect body;
    Point tip;
    bool above{};
};
// Prefer below the owner, flip to the roomier side and shift horizontally
// inside the surface. The tip stays over the owner even after that shift.
PopoverPlacement place_popover(Rect anchor,Point desired,Rect viewport,float gap=7);
struct EdgePanel {
    Id id{};
    Rect bounds;
    // Tab is a free interior obstacle. An edge panel pushes inward.
    DockEdge edge{DockEdge::Tab};
};
struct AttachmentSite {
    Id parent{};
    Point center{};
    float radius{};
};
struct ParentChange {
    Id child{}, previous{}, parent{};
};
class FloatingLayout {
    struct Offset { Point position, velocity, target; };
    std::map<Id,Offset> motion_;
    std::map<Id,Id> parents_;
public:
    // Recompute a view's target from its undisturbed bounds on each layout.
    // A parent's own obstacle can be excluded via ignore.
    Point avoid(Id, Rect home, Rect viewport, std::span<const EdgePanel>, float gap,
                Id ignore = 0, bool immediate = false);
    // Input is front to back, including any fixed strips. Returned bounds
    // are the resting obstacles; animate each view separately with advance().
    // A view is always solved from home rather than its last animated pose.
    std::vector<EdgePanel> arrange(Rect viewport, std::span<const EdgePanel> windows,
                                   float gap, bool immediate=false);
    Point displacement(Id) const;
    // Integrate the spring and return the current translation in points.
    Point advance(Id,float seconds,bool immediate=false);
    bool moving(Id) const;
    void forget(Id);
    Id parent(Id) const;
    // The owner of the content can map ParentChange to a different model.
    // Invalid cycles are rejected before changing the attachment graph.
    std::optional<ParentChange> reparent(Id child, Id parent);
    std::optional<ParentChange> drop(Id child, Point point, std::span<const AttachmentSite>);
    void clear() { motion_.clear(); parents_.clear(); }
};
} // namespace spiderui

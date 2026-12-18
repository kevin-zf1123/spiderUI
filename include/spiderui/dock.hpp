#pragma once
#include <spiderui/ui.hpp>
#include <optional>
#include <map>

namespace spiderui {

// View identities belong to the host. The same model may back any number of views.
// Node and view IDs are separate namespaces. Document is the non-removable viewport.
enum class DockEdge { Tab, Left, Right, Above, Below };
enum class DockFold { Open, Icons, Hidden };

struct DockNode {
    Id first{}, second{};
    Axis axis{Axis::Horizontal};
    float fraction{.5f};
    DockFold fold{DockFold::Open};
    std::vector<Id> tabs;
    Id active{};
    bool split() const { return first != 0; }
    friend bool operator==(const DockNode&, const DockNode&) = default;
};
struct DockFloat {
    Id root{};
    Rect bounds;
    std::optional<Point> desktop; // detached origin in global display coordinates
    friend bool operator==(const DockFloat&, const DockFloat&) = default;
};
struct DockState {
    static constexpr Id document = 1;
    Id root{document};
    std::map<Id, DockNode> nodes{{document, {}}};
    std::vector<DockFloat> floats; // back to front, in host coordinates
    friend bool operator==(const DockState&, const DockState&) = default;
};
struct DockCell {
    Id node{}, floating{};
    Rect area, divider;
    Axis fold_axis{};
};
struct DockMetrics {
    float gap{5}, icons{34}, handle{10};
    // Minimum width and height. Called with zero for the document.
    std::function<Point(Id)> minimum;
    std::function<Rect(const DockFloat&, Rect)> place_float;
};
class DockLayout {
    DockState data_;
    Id unused() const;
    void replace(Id from, Id to);
    void detach(Id view, Id& target);

public:
    static constexpr Id document = DockState::document;
    const DockState& state() const { return data_; }
    // Reject malformed or cyclic graphs before replacing the current workspace.
    void restore(DockState);
    Id stack(Id view) const;
    Id parent(Id node) const;
    std::vector<Id> views(Id node) const;
    // Add a new view or move an existing one. 'share' refers to the incoming side.
    // Dropping on a tab with before==0 appends the view.
    Id dock(Id view, Id target, DockEdge where, float share = .5f, Id before = 0);
    Id float_view(Id view, Rect);
    void close(Id view);
    void select(Id view);
    void resize(Id split, float fraction);
    void move_float(Id root, Rect, std::optional<Point> desktop = {});
    void raise(Id root);
    void fold(Id node, DockFold);
    // Returns split and leaf geometry. Constrained layouts leave the saved ratios intact.
    std::vector<DockCell> arrange(Rect, const DockMetrics& = {}) const;
};
} // namespace spiderui

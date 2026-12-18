#include <spiderui/dock.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace spiderui {
namespace {
void require(bool ok) {
    if (!ok)
        throw std::invalid_argument("Invalid dock layout");
}
bool extent(float v) {
    return std::isfinite(v) && v >= 0;
}
void valid_box(Rect r) {
    require(std::isfinite(r.x) && std::isfinite(r.y) && extent(r.w) && extent(r.h) && !r.empty() &&
            std::isfinite(r.x + r.w) && std::isfinite(r.y + r.h));
}
bool ratio(float f) {
    return f > 0 && f < 1;
}
void valid_fold(DockFold v) {
    require(v == DockFold::Open || v == DockFold::Icons || v == DockFold::Hidden);
}
bool has(const std::vector<Id>& ids, Id id) {
    return std::ranges::find(ids, id) != ids.end();
}
} // namespace

void DockLayout::restore(DockState state) {
    std::set<Id> seen, views;
    std::vector<Id> pending;
    const auto visit = [&](Id root, bool main) {
        pending.push_back(root);
        while (!pending.empty()) {
            auto id = pending.back();
            pending.pop_back();
            require(id && state.nodes.contains(id) && seen.insert(id).second);
            const auto& n = state.nodes.at(id);
            valid_fold(n.fold);
            require(n.axis == Axis::Horizontal || n.axis == Axis::Vertical);
            require(ratio(n.fraction));
            if (id == document) {
                require(main && n.fold == DockFold::Open && n.tabs.empty() && !n.active && !n.first && !n.second);
            } else if (n.split()) {
                require(n.tabs.empty() && !n.active);
                pending.push_back(n.second);
                pending.push_back(n.first);
            } else {
                require(!n.second && n.active && has(n.tabs, n.active));
                for (auto tab : n.tabs)
                    require(tab && views.insert(tab).second);
            }
        }
    };
    visit(state.root, true);
    require(seen.contains(document));
    for (const auto& frame : state.floats) {
        if (frame.desktop)
            require(std::isfinite(frame.desktop->x) && std::isfinite(frame.desktop->y));
        valid_box(frame.bounds);
        visit(frame.root, false);
    }
    require(state.nodes.size() == seen.size());
    // The path to the document must always remain visible.
    std::map<Id, Id> parents;
    for (const auto& [id, n] : state.nodes)
        if (n.split())
            parents[n.first] = parents[n.second] = id;
    for (Id id = document; id; id = parents[id])
        require(state.nodes.at(id).fold == DockFold::Open);
    data_ = std::move(state);
}
Id DockLayout::unused() const {
    Id next = 1;
    for (const auto& [id, _] : data_.nodes) {
        if (next != id)
            break;
        ++next;
    }
    return next;
}
Id DockLayout::parent(Id id) const {
    if (id)
        for (const auto& [k, n] : data_.nodes)
            if (n.first == id || n.second == id)
                return k;
    return 0;
}
Id DockLayout::stack(Id view) const {
    if (view)
        for (const auto& [k, n] : data_.nodes)
            if (has(n.tabs, view))
                return k;
    return 0;
}
std::vector<Id> DockLayout::views(Id node) const {
    std::vector<Id> result, pending{node};
    while (!pending.empty()) {
        const auto& n = data_.nodes.at(pending.back());
        pending.pop_back();
        if (n.split()) {
            pending.push_back(n.second);
            pending.push_back(n.first);
        } else
            result.insert(result.end(), n.tabs.begin(), n.tabs.end());
    }
    return result;
}
void DockLayout::replace(Id from, Id to) {
    if (auto p = parent(from)) {
        auto& n = data_.nodes.at(p);
        (n.first == from ? n.first : n.second) = to;
    } else if (data_.root == from)
        data_.root = to;
    else {
        auto f = std::ranges::find(data_.floats, from, &DockFloat::root);
        if (to)
            f->root = to;
        else
            data_.floats.erase(f);
    }
}
void DockLayout::detach(Id view, Id& target) {
    const Id leaf = stack(view);
    if (!leaf)
        return;
    auto& n = data_.nodes.at(leaf);
    auto at = n.tabs.erase(std::ranges::find(n.tabs, view));
    if (!n.tabs.empty()) {
        if (n.active == view)
            n.active = at == n.tabs.end() ? n.tabs.back() : *at;
        return;
    }
    if (auto p = parent(leaf)) {
        const auto& split = data_.nodes.at(p);
        Id sibling = split.first == leaf ? split.second : split.first;
        if (target == p)
            target = sibling;
        if (split.fold != DockFold::Open)
            data_.nodes.at(sibling).fold = split.fold;
        replace(p, sibling);
        data_.nodes.erase(p);
    } else
        replace(leaf, 0);
    data_.nodes.erase(leaf);
}
void DockLayout::close(Id view) {
    Id unused_target = 0;
    detach(view, unused_target);
}
void DockLayout::select(Id view) {
    Id node = stack(view);
    require(node != 0);
    data_.nodes.at(node).active = view;
    for (; node; node = parent(node))
        data_.nodes.at(node).fold = DockFold::Open;
}
Id DockLayout::dock(Id view, Id target, DockEdge where, float share, Id before) {
    require(view && data_.nodes.contains(target));
    const auto& dest = data_.nodes.at(target);
    if (where == DockEdge::Tab) {
        require(!dest.split() && target != document && (!before || has(dest.tabs, before)));
        if (view == before) {
            select(view);
            return target;
        }
    } else {
        require((where == DockEdge::Left || where == DockEdge::Right || where == DockEdge::Above ||
                 where == DockEdge::Below) &&
                ratio(share) && ratio(1 - share) && !before);
    }
    if (dest.tabs.size() == 1 && dest.active == view) {
        select(view);
        return target;
    }
    detach(view, target);
    if (where == DockEdge::Tab) {
        auto& n = data_.nodes.at(target);
        n.tabs.insert(std::ranges::find(n.tabs, before), view);
        select(view);
        return target;
    }
    const auto leaf = unused();
    auto& n = data_.nodes[leaf];
    n.tabs = {view};
    n.active = view;
    const auto split = unused();
    replace(target, split);
    const bool start = where == DockEdge::Left || where == DockEdge::Above;
    auto& pair = data_.nodes[split];
    pair.first = start ? leaf : target;
    pair.second = start ? target : leaf;
    pair.fraction = start ? share : 1 - share;
    pair.axis = where == DockEdge::Left || where == DockEdge::Right ? Axis::Horizontal : Axis::Vertical;
    select(view);
    return leaf;
}
Id DockLayout::float_view(Id view, Rect b) {
    require(view != 0);
    valid_box(b);
    close(view);
    auto leaf = unused();
    auto& n = data_.nodes[leaf];
    n.tabs = {view};
    n.active = view;
    data_.floats.push_back({leaf, b, {}});
    return leaf;
}
void DockLayout::resize(Id id, float fraction) {
    auto& node = data_.nodes.at(id);
    require(node.split() && ratio(fraction));
    node.fraction = fraction;
}
void DockLayout::fold(Id node, DockFold fold) {
    valid_fold(fold);
    if (fold != DockFold::Open)
        for (Id id = document; id; id = parent(id))
            require(node != id);
    data_.nodes.at(node).fold = fold;
}
void DockLayout::move_float(Id root, Rect r, std::optional<Point> desktop) {
    if (desktop) require(std::isfinite(desktop->x) && std::isfinite(desktop->y));
    valid_box(r);
    auto f = std::ranges::find(data_.floats, root, &DockFloat::root);
    require(f != data_.floats.end());
    f->bounds = r;
    f->desktop = desktop;
}
void DockLayout::raise(Id root) {
    auto& frames = data_.floats;
    auto f = std::ranges::find(frames, root, &DockFloat::root);
    require(f != frames.end());
    std::rotate(f, f + 1, frames.end());
}
std::vector<DockCell> DockLayout::arrange(Rect host, const DockMetrics& m) const {
    valid_box(host);
    require(extent(m.gap) && extent(m.icons) && extent(m.handle));
    const auto& nodes = data_.nodes;
    std::vector<DockCell> cells;
    std::map<Id, Point> sizes;
    std::vector<std::pair<Id, Axis>> order{{data_.root, Axis::Vertical}};
    for (const auto& f : data_.floats)
        order.emplace_back(f.root, Axis::Vertical);
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto& node = nodes.at(order[i].first);
        if (node.split() && node.fold == DockFold::Open) {
            order.emplace_back(node.first, node.axis);
            order.emplace_back(node.second, node.axis);
        }
    }
    for (auto i = order.rbegin(); i != order.rend(); ++i) {
        const auto& [id, axis] = *i;
        const auto& n = nodes.at(id);
        Point size;
        if (n.fold != DockFold::Open) {
            const float length = n.fold == DockFold::Icons ? m.icons : m.handle;
            size = axis == Axis::Horizontal ? Point{length, 0} : Point{0, length};
        } else if (n.split()) {
            auto a = sizes.at(n.first), b = sizes.at(n.second);
            size = n.axis == Axis::Horizontal ? Point{a.x + b.x + m.gap, std::max(a.y, b.y)}
                                              : Point{std::max(a.x, b.x), a.y + b.y + m.gap};
        } else if (m.minimum)
            size = m.minimum(n.active);
        require(extent(size.x) && extent(size.y));
        sizes.emplace(id, size);
    }
    std::vector<DockCell> work;
    const auto append = [&](Id root, Id floating, Rect bounds) {
        work.push_back({root, floating, bounds, {}, Axis::Vertical});
        while (!work.empty()) {
            auto cell = work.back();
            work.pop_back();
            const auto& n = nodes.at(cell.node);
            const auto area = cell.area;
            if (n.split() && n.fold == DockFold::Open) {
                const bool x = n.axis == Axis::Horizontal;
                const float length = x ? area.w : area.h;
                const auto a = sizes.at(n.first), b = sizes.at(n.second);
                const float lo = x ? a.x : a.y, hi = x ? b.x : b.y;
                const float gap = std::min(m.gap, length);
                const float space = length - gap;
                float cut = space * n.fraction;
                if (lo + hi > space)
                    cut = space * (lo / (lo + hi));
                else if (nodes.at(n.first).fold != DockFold::Open)
                    cut = lo;
                else if (nodes.at(n.second).fold != DockFold::Open)
                    cut = space - hi;
                else
                    cut = std::clamp(cut, lo, std::max(lo, space - hi));
                Rect left = area, right = area;
                auto& bar = cell.divider;
                if (x) {
                    left.w = cut;
                    bar = {area.x + cut, area.y, gap, area.h};
                    right.x = bar.x + gap;
                    right.w = std::max(0.f, space - cut);
                } else {
                    left.h = cut;
                    bar = {area.x, area.y + cut, area.w, gap};
                    right.y = bar.y + gap;
                    right.h = std::max(0.f, space - cut);
                }
                work.push_back({n.second, floating, right, {}, n.axis});
                work.push_back({n.first, floating, left, {}, n.axis});
            }
            cells.push_back(cell);
        }
    };
    append(data_.root, 0, host);
    for (const auto& f : data_.floats) {
        auto b = f.bounds;
        auto s = sizes.at(f.root);
        b.w = std::max(b.w,s.x);
        b.h = nodes.at(f.root).fold == DockFold::Open ? std::max(b.h,s.y) : s.y;
        if (m.place_float) {
            b=m.place_float(f,b);
            valid_box(b);
        } else {
            b.w=std::min(b.w,host.w);
            b.h=std::min(b.h,host.h);
            b.x = std::clamp(b.x, host.x, std::max(host.x, host.x + host.w - b.w));
            b.y = std::clamp(b.y, host.y, std::max(host.y, host.y + host.h - b.h));
        }
        append(f.root, f.root, b);
    }
    return cells;
}
} // namespace spiderui

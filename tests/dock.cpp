#include <spiderui/dock.hpp>
#include <algorithm>
#include <limits>
#include <iostream>
#include <stdexcept>

using namespace spiderui;
namespace {
void check(bool ok, const char* what) {
    if (!ok)
        throw std::runtime_error(what);
}
template <class F> void rejects(F f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Unexpectedly accepted invalid input");
}
DockCell cell(const std::vector<DockCell>& cells, Id node) {
    auto i = std::ranges::find(cells, node, &DockCell::node);
    if (i == cells.end())
        throw std::runtime_error("Missing cell");
    return *i;
}
} // namespace
int main() {
    DockLayout d;
    auto a = d.dock(100, d.document, DockEdge::Left, .25f);
    auto b = d.dock(101, a, DockEdge::Below);
    auto left = d.parent(a);
    d.dock(102, b, DockEdge::Tab);
    d.dock(103, b, DockEdge::Tab, .5f, 102);
    check(d.views(left) == std::vector<Id>{100, 101, 103, 102}, "nested split and insertion");
    d.dock(102, b, DockEdge::Tab, .5f, 101);
    check(d.views(b) == std::vector<Id>{102, 101, 103}, "tab reorder");
    d.select(101);
    d.close(101);
    check(d.state().nodes.at(b).active == 103, "activate adjacent tab");
    auto before = d.state();
    auto cells = d.arrange({10, 20, 805, 405});
    check(cell(cells, a).area == Rect{10, 20, 200, 200} && cell(cells, b).area == Rect{10, 225, 200, 200},
          "split geometry");
    check(cell(cells, d.document).area == Rect{215, 20, 600, 405}, "viewport geometry");
    d.fold(left, DockFold::Icons);
    cells = d.arrange({10, 20, 805, 405});
    check(cell(cells, left).area.w == 34 && cell(cells, d.document).area.w == 766, "group collapse");
    d.fold(left, DockFold::Hidden);
    d.select(100);
    check(before == d.state(), "resume proportions and active tabs");
    d.resize(d.state().root, .75f);
    DockMetrics metrics;
    metrics.minimum = [](auto view) { return view ? Point{100, 60} : Point{400, 300}; };
    check(cell(d.arrange({10, 20, 805, 405}, metrics), d.document).area.w == 400, "respect pane minimum");
    d.arrange({10, 20, 2, 2}, metrics);
    check(cell(d.arrange({10, 20, 2005, 405}, metrics), d.document).area.w == 500,
          "constrained resize retained proportions");
    d.restore(before);
    auto fl = d.float_view(100, {1200, -60, 150, 240});
    check(!d.state().nodes.contains(left) || fl == left, "remove obsolete splitter");
    auto rect = cell(d.arrange({10, 20, 805, 405}), fl).area;
    check(rect == Rect{665, 20, 150, 240}, "rescue offscreen panel");
    auto g = d.float_view(102, {40, 50, 200, 230});
    d.raise(fl);
    d.move_float(fl, {60, 60, 180, 200});
    check(d.state().floats.front().root == g && d.state().floats.back().bounds.w == 180, "float order and resize");
    d.dock(103, fl, DockEdge::Right);
    check(d.views(d.state().floats.back().root) == std::vector<Id>{100, 103}, "floating group");
    d.dock(102, d.document, DockEdge::Below);
    d.dock(100, d.stack(102), DockEdge::Tab);
    d.dock(103, d.stack(102), DockEdge::Tab);
    check(d.state().floats.empty() && d.views(d.state().root) == std::vector<Id>{102, 100, 103},
          "redock all views");
    d.dock(102, d.stack(102), DockEdge::Above);
    d.dock(102, d.parent(d.stack(102)), DockEdge::Right);
    check(d.views(d.state().root) == std::vector<Id>{100, 103, 102}, "retarget removed parent");
    auto valid = d.state();
    auto corrupt = before;
    corrupt.nodes.at(left).first = corrupt.root;
    rejects([&] { d.restore(corrupt); });
    corrupt = before;
    corrupt.nodes.at(b).tabs.push_back(100);
    rejects([&] { d.restore(corrupt); });
    corrupt = before;
    corrupt.nodes.at(corrupt.root).fold = DockFold::Icons;
    rejects([&] { d.restore(corrupt); });
    corrupt = before;
    corrupt.nodes.at(b).active = 42;
    rejects([&] { d.restore(corrupt); });
    rejects([&] { d.float_view(100, {0, 1, 2, std::numeric_limits<float>::infinity()}); });
    rejects([&] { d.fold(d.document, DockFold::Hidden); });
    rejects([&] { d.dock(100, d.document, DockEdge::Tab); });
    check(valid == d.state(), "bad input replaced valid layout");
    d.close(102);
    d.close(103);
    d.close(100);
    check(d.state() == DockState{}, "remove all panels retains document");
    std::cout << "Dock split, tabs, folding, float and restore passed\n";
}

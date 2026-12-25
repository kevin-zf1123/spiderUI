#include <spiderui/floating.hpp>
#include "backdrop.hpp"
#include <spiderui/ui.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

namespace spiderui {
namespace {
bool focusable(Kind k) {
    return k == Kind::Button || k == Kind::Slider || k == Kind::Dropdown || k == Kind::TextField ||
           k == Kind::Canvas;
}
double clamp_value(const Widget& w, double v) {
    if (!std::isfinite(v))
        throw std::invalid_argument("Nonfinite control value");
    if (w.kind == Kind::Dropdown)
        return w.items.empty() ? 0 : std::clamp(std::round(v), 0., double(w.items.size() - 1));
    return std::clamp(v, w.minimum, w.maximum);
}
void validate(Rect r) {
    if (!std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.w) || !std::isfinite(r.h) ||
        !std::isfinite(r.x + r.w) || !std::isfinite(r.y + r.h) || r.w < 0 || r.h < 0)
        throw std::invalid_argument("Invalid widget bounds");
}
struct Positioned {
    Id id;
    Rect box, clip;
    bool enabled;
    Id surface;
    bool modal;
};
constexpr float row_height = 30;
} // namespace

struct Scene::Impl {
    struct Node {
        Widget w;
        std::uint64_t order{}, instance{};
        float content_height{}, scroll{}, step{};
        mutable std::vector<const Node*> children;
        mutable std::size_t position{};
        float range() const { return std::max(0.f, content_height - w.bounds.h); }
    };
    static constexpr float rail = 10;
    Scene& scene;
    std::map<Id, Node> nodes;
    // Geometry and modal ownership only change on structural edits. In
    // particular, a new pen packet must not sort the whole workspace.
    mutable std::vector<Positioned> positions;
    mutable bool positions_valid{};
    // Map nodes have stable addresses until a structural edit. Translating
    // a window or scrolling a list changes bounds but not the sibling order.
    mutable bool links_valid{};
    mutable std::vector<const Node*> roots;
    mutable Id current_modal{};
    struct LensMargin {
        Glass glass;
        float scale, reach;
    };
    std::vector<LensMargin> margins;
    struct Surface {
        Rect viewport{}, popup_area{};
        std::vector<Rect> damage, lens_footprints;
        float scale{};
    };
    std::map<Id,Surface> surfaces{{0, {}}};
    unsigned mouse_button{};
    // Pen-tip packets have no SDL mouse click count. Preserve the packet and
    // pressure stream, judging only completed taps on the same control.
    struct PenTap {
        Id target{},surface{};
        Device kind{};
        std::uint64_t pointer{},down{},up{};
        unsigned button{},modifiers{},count{};
        Point start{};
        bool held{},moved{};
        static std::uint64_t stamp(const Event& e) {
            if (e.time_ns) return e.time_ns;
            return std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        }
        unsigned edge(Id id,const Event& e) {
            const auto now=stamp(e);
            const float travel=std::hypot(e.position.x-start.x,e.position.y-start.y);
            if(e.type==Input::Down) {
                const bool again=!held && id==target && kind==e.device && surface==e.surface &&
                    pointer==e.pointer && button==e.button && modifiers==e.modifiers &&
                    up && now>=up && now-up<=450000000 && travel<=13;
                *this={id,e.surface,e.device,e.pointer,now,0,e.button,e.modifiers,
                    e.clicks ? e.clicks : again ? 2u : 1u,e.position,true,false};
            } else if (held && id==target && pointer==e.pointer && kind==e.device) {
                moved|=travel>drag_threshold(e.device);
                if (e.type==Input::Up) {
                    held=false;
                    if(!moved && count==1 && now>=down && now-down<=400000000)up=now;
                }
            }
            return count;
        }
    } pen_tap;
    std::uint64_t serial{};
    Theme theme{Theme::Dark};
    Glass optics;
    std::optional<Color> glass_tint;
    std::uint64_t hover_pointer{};
    Device hover_device{Device::Mouse};
    Id auxiliary{};
    Event held_contact{};
    Id focus{}, hover{}, capture{}, popup{}, tip{};
    struct Context {
        Point anchor;
        std::vector<MenuItem> rows;
        struct Level {
            std::vector<MenuItem> rows;
            Rect rect;
            std::size_t choice{}, first{};
            float offset{};
        };
        struct Pending {
            std::size_t level{}, index{};
            std::chrono::steady_clock::time_point when;
        };
        std::vector<Level> parents;
        Rect rect{};
        std::optional<Pending> hover;
        std::function<void(std::string_view)> invoke;
    };
    std::unique_ptr<Context> menu;
    struct Hold {
        Id owner;
        Event down;
        std::chrono::steady_clock::time_point since;
    };
    std::unique_ptr<Hold> hold;
    std::uint64_t pointer{};
    struct TouchGroup {
        std::map<std::uint64_t, Point> fingers, positions;
        bool ended{};
        std::chrono::steady_clock::time_point start;
        std::uint64_t start_ns{}, time_ns{};
        Id surface{};
        unsigned peak{}, total{};
        bool rejected{};
        std::chrono::steady_clock::duration elapsed() const {
            using namespace std::chrono;
            if (start_ns && time_ns >= start_ns &&
                time_ns - start_ns <= std::uint64_t(std::numeric_limits<nanoseconds::rep>::max()))
                return duration_cast<steady_clock::duration>(nanoseconds(time_ns - start_ns));
            return steady_clock::now() - start;
        }
    } touches;
    TapOptions tap_options;
    std::function<void(unsigned)> tap;
    std::function<bool(const Event&)> input;
    std::function<bool(const TouchGesture&)> multi;
    Device device{};
    struct TouchScroll {
        Id host{};
        std::uint64_t instance{};
        Point start{};
        float offset{};
        bool active{};
    } drag;
    struct ListTouch {
        float start{},offset{};
        bool active{}, dragging{};
        Device device{};
        std::uint64_t pointer{};
        bool thumb{};
    } list_touch;
    float list_offset{};
    struct ChoiceDrag {
        Id owner{};
        Point start{};
        std::size_t first{},next{};
        bool moved{},vertical{};
    } choice_drag;
    Id wheel_owner{},wheel_surface{};
    Device wheel_device{};
    float wheel_steps{};
    std::uint64_t wheel_stamp{};
    bool page_scroll{};
    bool scrolling{};
    float grab{};
    Point mouse{};
    std::size_t choice{}, first_row{}, caret{};
    bool select_all{};
    std::chrono::steady_clock::time_point hover_since;
    bool tip_armed{};
    std::string composition;
    bool active{true}, touch_enabled{true}, pen_first{};
    explicit Impl(Scene& owner) : scene(owner) {}
    std::uint64_t instance(Id id) const {
        auto it = nodes.find(id);
        return it == nodes.end() ? 0 : it->second.instance;
    }
    bool exists(Id id) const { return nodes.contains(id); }
    Widget& get(Id id) { return nodes.at(id).w; }
    const Widget& get(Id id) const { return nodes.at(id).w; }
    bool inside(Id id, Id ancestor) const {
        for (; id; id = get(id).parent)
            if (id == ancestor)
                return true;
        return !ancestor;
    }
    const Positioned* positioned(Id id) const {
        if(!positions_valid)return nullptr;
        const auto pos=nodes.at(id).position;
        return pos<positions.size() && positions[pos].id==id?&positions[pos]:nullptr;
    }
    Rect box(Id id) const {
        if(auto* cached=positioned(id))return cached->box;
        auto r = get(id).bounds;
        for (Id parent = get(id).parent; parent; parent = get(parent).parent) {
            auto b = get(parent).bounds;
            r.x += b.x;
            r.y += b.y - nodes.at(parent).scroll;
        }
        return r;
    }
    Rect clip(Id id) const {
        if(auto* cached=positioned(id))return cached->clip;
        auto r = scene.viewport(scene.surface_of(id));
        const Id self = id;
        for (; id; id = get(id).parent) {
            if (!get(id).visible)
                return {};
            auto b = box(id);
            if (id != self && nodes.at(id).range() > 0)
                b.w = std::max(0.f, b.w - rail);
            r = r.clipped(b);
        }
        return r;
    }
    Rect paint_clip(Id id, Rect content) const {
        const auto& w = get(id);
        if (content.empty() || w.paint_extent.empty() || w.kind != Kind::Canvas || w.parent)
            return content;
        return content.united(w.paint_extent).clipped(scene.viewport(w.surface));
    }
    const std::vector<Positioned>& ordered() const {
        if (positions_valid)
            return positions;
        current_modal = 0;
        if(!links_valid) {
            roots.clear();
            for(auto& [_,node]:nodes)node.children.clear();
            for(auto& [_,node]:nodes)if(node.w.visible) {
                auto& group=node.w.parent?nodes.at(node.w.parent).children:roots;
                group.push_back(&node);
            }
            auto order=[](const Node* a,const Node* b) {
                if((a->w.kind==Kind::Modal)!=(b->w.kind==Kind::Modal))
                    return a->w.kind!=Kind::Modal;
                return a->w.z!=b->w.z?a->w.z<b->w.z:a->order<b->order;
            };
            std::ranges::sort(roots,order);
            for(auto& [_,node]:nodes)
                if(node.children.size()>1)std::ranges::sort(node.children,order);
            links_valid=true;
        }
        auto& result=positions;
        result.clear();
        result.reserve(nodes.size());
        const auto append=[&](auto&& self,const Node& node,Point origin,Rect limit,bool enabled,Id surface)->void {
            const auto& w=node.w;
            Rect r=w.bounds;
            r.x+=origin.x;
            r.y+=origin.y;
            const auto visible=limit.clipped(r);
            if(visible.empty())return;
            const auto modal=w.kind==Kind::Modal;
            if(modal)current_modal=w.id;
            node.position=result.size();
            result.push_back({w.id,r,visible,enabled && w.enabled,surface,modal});
            if(node.children.empty())return;
            auto contents=r;
            if(node.range()>0)contents.w=std::max(0.f,contents.w-rail);
            auto child_clip=visible.clipped(contents);
            for(auto* child:node.children)
                self(self,*child,{r.x,r.y-node.scroll},child_clip,enabled && w.enabled,surface);
        };
        for(auto* root:roots)append(append,*root,{},scene.viewport(root->w.surface),true,root->w.surface);
        positions_valid = true;
        return result;
    }
    Id modal() const {
        ordered();
        return current_modal;
    }
    bool enabled(Id id) const {
        if (!exists(id) || !inside(id, modal()) || clip(id).empty())
            return false;
        for (; id; id = get(id).parent)
            if (!get(id).enabled)
                return false;
        return true;
    }
    void invalidate(Rect r, Id surface) {
        auto& output=surfaces.at(surface);
        auto& damage=output.damage;
        r = r.clipped(output.viewport);
        if (r.empty() || (damage.size() == 1 && damage.front() == output.viewport))
            return;
        if (r == output.viewport) {
            damage.assign(1, output.viewport);
            return;
        }
        for (std::size_t i = 0; i < damage.size();) {
            if (damage[i].clipped(r).empty()) {
                ++i;
                continue;
            }
            if (damage[i].united(r) == damage[i])
                return;
            r = r.united(damage[i]);
            damage.erase(damage.begin() + i);
            i = 0;
        }
        damage.push_back(r);
    }
    void refresh(Id id) {
        if(!exists(id))return;
        auto surface=scene.surface_of(id);
        const auto& state=surfaces.at(surface);
        if(state.damage.size()==1 && state.damage.front()==state.viewport)return;
        invalidate(paint_clip(id, clip(id)), surface);
    }
    void refresh_contact(Id id) {
        if (exists(id) && get(id).kind == Kind::Canvas && get(id).local_contact_damage)
            return;
        refresh(id);
    }
    void notify(Id id, const Event& e) {
        if (!exists(id))
            return;
        auto fn = get(id).on_event;
        if (fn)
            fn(scene, id, e);
    }
    void emit(Id id, Input type, Event e = {}) {
        e.type = type;
        notify(id, e);
    }
    void change_focus(Id id) {
        if (focus == id)
            return;
        const auto old = focus;
        const auto version = instance(id);
        focus = id;
        composition.clear();
        select_all = false;
        caret = id && get(id).kind == Kind::TextField ? get(id).text.size() : 0;
        refresh_contact(old);
        refresh_contact(id);
        if (old)
            emit(old, Input::Blur);
        if (id && focus == id && instance(id) == version)
            emit(id, Input::Focus);
    }
    void emit_contacts(Input phase) {
        if (!multi || touches.fingers.size() < 2 || touches.ended)
            return;
        std::vector<Point> start, current;
        for (auto& [key, p] : touches.fingers) {
            start.push_back(p);
            current.push_back(touches.positions.at(key));
        }
        auto callback = multi;
        if (callback({phase, start, current, touches.elapsed(), touches.surface}))
            touches.rejected = true;
        if (phase == Input::Up || phase == Input::Cancel)
            touches.ended = true;
    }
    void cancel_auxiliary() {
        const auto id=std::exchange(auxiliary,0);
        if (id && exists(id)) emit(id,Input::Cancel,held_contact);
    }
    void cancel() {
        pen_tap={};
        hold.reset();
        drag = {};
        list_touch = {};
        choice_drag={};
        auto id = capture;
        capture = 0;
        scrolling = false;
        if (id) {
            refresh_contact(id);
            Event e{};
            e.pointer = pointer;
            e.device = device;
            e.position = mouse;
            emit(id, Input::Cancel, e);
        }
    }
    void close_tip() {
        if (tip) {
            scene.invalidate_surface(scene.surface_of(tip));
            tip = 0;
        }
    }
    void close_popup() {
        if (popup) {
            scene.invalidate_surface(scene.surface_of(popup));
            popup = 0;
            menu.reset();
            list_touch = {};
            list_offset=0;
        }
    }
    void reconcile() {
        if (auxiliary && !enabled(auxiliary)) cancel_auxiliary();
        if (capture && !enabled(capture))
            cancel();
        if (focus && (!enabled(focus) || !focusable(get(focus).kind)))
            change_focus(0);
        if (hover && !enabled(hover)) {
            hover = 0;
            close_tip();
        }
        if (popup && (!enabled(popup) || (!menu && (get(popup).kind != Kind::Dropdown || get(popup).items.empty()))))
            close_popup();
    }
    Rect thumb(Id id) const {
        const auto& n = nodes.at(id);
        const auto r = box(id);
        if (n.range() <= 0 || r.h <= 0 || r.w <= 0)
            return {};
        const float h = std::min(r.h, std::max(rail, r.h * (r.h / n.content_height)));
        return {r.x + r.w - rail, r.y + (r.h - h) * (n.scroll / n.range()), rail, h};
    }
    bool scroll(Id id, float offset) {
        auto& n = nodes.at(id);
        if (!std::isfinite(offset))
            return false;
        offset = std::clamp(offset, 0.f, n.range());
        if (n.scroll == offset)
            return false;
        n.scroll = offset;
        positions_valid = false;
        if (inside(hover, id))
            hover = 0;
        close_tip();
        close_popup();
        refresh(id);
        reconcile();
        return true;
    }
    void drag_thumb(Id id, float y) {
        const auto r = box(id);
        const auto travel = r.h - thumb(id).h;
        if (travel > 0)
            scroll(id, nodes.at(id).range() * std::clamp((y - r.y - grab) / travel, 0.f, 1.f));
    }
    Id scroll_host(Point point, Id surface) const {
        const auto& order = ordered();
        for (auto i = order.rbegin(); i != order.rend(); ++i) {
            if(scene.surface_of(i->id)!=surface) continue;
            const auto& w = get(i->id);
            if (w.kind == Kind::Modal && !i->clip.contains(point))
                return 0;
            if (!i->clip.contains(point) || (w.hit_test && !w.hit_test(point, i->box)))
                continue;
            if ((w.kind == Kind::Label || w.kind == Kind::Group) && !nodes.at(i->id).range())
                continue;
            for (auto id = i->id; id; id = get(id).parent)
                if (nodes.at(id).range() > 0 && enabled(id))
                    return id;
            break;
        }
        return 0;
    }
    bool scroll_touch(const Event& e) {
        if (e.device != Device::Touch || scrolling)
            return false;
        if (e.type == Input::Down) {
            drag = {};
            if (auto id = scroll_host(e.position,e.surface))
                drag = {id, instance(id), e.position, nodes.at(id).scroll};
            return false;
        }
        if (!drag.host || !(e.type == Input::Up || e.type == Input::Move))
            return false;
        if (instance(drag.host) != drag.instance) {
            drag = {};
            return false;
        }
        const float dx = e.position.x - drag.start.x, dy = e.position.y - drag.start.y;
        if (!drag.active && std::abs(dx) > drag_threshold(e.device) && std::abs(dx) > std::abs(dy)) {
            drag = {};
            return false;
        }
        if (!drag.active && std::abs(dy) > drag_threshold(e.device)) {
            auto saved = drag;
            cancel();
            if (instance(saved.host) != saved.instance || !enabled(saved.host))
                return true;
            drag = saved;
            drag.active = true;
            capture = drag.host;
            pointer = e.pointer;
            device = e.device;
        }
        if (!drag.active) {
            if (e.type == Input::Up)
                drag = {};
            return false;
        }
        const auto host = drag.host;
        scroll(host, drag.offset - dy);
        if (e.type == Input::Up) {
            drag = {};
            capture = 0;
            refresh(host);
        }
        return true;
    }
    bool wheel(const Event& e) {
        // A disabled child can still sit inside a scrollable container.
        const auto& order = ordered();
        for (auto it = order.rbegin(); it != order.rend(); ++it) {
            if(scene.surface_of(it->id)!=e.surface) continue;
            if (get(it->id).kind == Kind::Modal && !it->clip.contains(e.position))
                return false;
            if (!it->clip.contains(e.position))
                continue;
            const auto& n = nodes.at(it->id);
            if (n.w.kind == Kind::Canvas && n.w.accepts_trackpad && enabled(it->id))
                return false;
            if ((n.w.kind == Kind::Group || n.w.kind == Kind::Label) && n.range() == 0)
                continue;
            for (auto id = it->id; id; id = get(id).parent) {
                const auto& parent = nodes.at(id);
                const auto delta=e.type==Input::Pan ? e.wheel.y : e.wheel.y*parent.step;
                if (parent.range() > 0 && enabled(id) && scroll(id, parent.scroll - delta))
                    return true;
            }
            break;
        }
        return false;
    }
    void move_focus(bool reverse, Id surface) {
        const auto m = modal();
        std::vector<Id> route;
        for (auto p : ordered())
            if (scene.surface_of(p.id)==surface && p.enabled && inside(p.id, m) && focusable(get(p.id).kind))
                route.push_back(p.id);
        if (route.empty())
            return;
        if (reverse)
            std::ranges::reverse(route);
        auto it = std::ranges::find(route, focus);
        if (it == route.end() || ++it == route.end())
            it = route.begin();
        change_focus(*it);
    }
    std::size_t list_size() const { return menu ? menu->rows.size() : get(popup).items.size(); }
    bool selectable(std::size_t i) const {
        if (!menu)
            return true;
        auto& row = menu->rows.at(i);
        return row.enabled && !row.title.empty();
    }
    void first_choice() {
        choice = first_row = 0;
        list_offset=0;
        while (choice < list_size() && !selectable(choice))
            ++choice;
        if (choice == list_size())
            choice = 0;
    }
    void parent_menu() {
        if (!menu || menu->parents.empty())
            return;
        auto prior = std::move(menu->parents.back());
        menu->parents.pop_back();
        prior.rows[prior.choice].children = std::move(menu->rows);
        menu->rows = std::move(prior.rows);
        menu->rect = prior.rect;
        choice = prior.choice;
        first_row = prior.first;
        list_offset = prior.offset;
        menu->hover.reset();
        scene.invalidate_surface(scene.surface_of(popup));
    }
    Rect menu_viewport() const { return surfaces.at(scene.surface_of(popup)).popup_area; }
    Rect menu_size(const std::vector<MenuItem>& rows) const {
        auto viewport = menu_viewport();
        float width = 170;
        for (const auto& item : rows) {
            const auto glyphs = std::ranges::count_if(item.title, [](unsigned char c) { return (c & 192) != 128; });
            width = std::max(width, 56.f + 13.f * glyphs + 8.f * item.shortcut.size());
        }
        return {0, 0, std::min(width, viewport.w), std::min(viewport.h, row_height * rows.size())};
    }
    Rect list_box() const {
        if (!menu)
            return anchor_menu().body;
        auto viewport = menu_viewport();
        auto r = menu->rect;
        r.w = std::min(r.w, viewport.w);
        r.h = std::min(r.h, viewport.h);
        r.x = std::clamp(r.x, viewport.x, viewport.x + (viewport.w - r.w));
        r.y = std::clamp(r.y, viewport.y, viewport.y + (viewport.h - r.h));
        return r;
    }
    void open_branch() {
        if (!menu || choice >= list_size() || !selectable(choice))
            return;
        const auto& items = menu->rows[choice].children;
        if (items.empty())
            return;
        const auto viewport = menu_viewport();
        auto r = menu_size(items), parent = list_box();
        r.y = std::clamp(parent.y + row_height * float(choice) - list_position(), viewport.y,
                         viewport.y + (viewport.h - r.h));
        // Follow the opening side of the previous branch, switching at an edge.
        const bool left = !menu->parents.empty() && parent.x < menu->parents.back().rect.x;
        bool right = parent.x + parent.w + r.w <= viewport.x + viewport.w;
        if ((!right || left) && parent.x - viewport.x >= r.w)
            r.x = parent.x - r.w;
        else if (right)
            r.x = parent.x + parent.w;
        else {
            // Preserve a touch target for the parent on a very narrow screen.
            // Keep its new position after closing the child so it stays under the pointer.
            const float total = parent.w + r.w;
            if (total > viewport.w) {
                parent.w = std::max(0.f, std::min(parent.w, viewport.w * .42f));
                r.w = std::max(0.f, viewport.w - parent.w);
            }
            if (left) {
                parent.x = viewport.x + r.w;
                r.x = viewport.x;
            } else {
                r.x = viewport.x + (viewport.w - r.w);
                parent.x = std::max(viewport.x, r.x - parent.w);
            }
        }
        // Parents own their children. Move the active rows down, restoring
        // them on return so repeated opens do not duplicate whole menu trees.
        auto children = std::move(menu->rows[choice].children);
        menu->parents.push_back({std::move(menu->rows), parent, choice, first_row, list_offset});
        menu->rows = std::move(children);
        menu->rect = r;
        menu->hover.reset();
        first_choice();
        scene.invalidate_surface(scene.surface_of(popup));
    }
    void hover_menu(std::size_t level, std::size_t index) {
        if (!menu)
            return;
        auto& current = menu->hover;
        if (current && current->level == level && current->index == index)
            return;
        current = Context::Pending{level, index, std::chrono::steady_clock::now() + std::chrono::milliseconds(145)};
    }
    void show_hover(std::chrono::steady_clock::time_point now) {
        if (!menu || !menu->hover || now < menu->hover->when || list_touch.active)
            return;
        const auto pending = *menu->hover;
        menu->hover.reset();
        if (pending.level > menu->parents.size())
            return;
        while (menu->parents.size() > pending.level)
            parent_menu();
        if (pending.index >= list_size())
            return;
        choice = pending.index;
        invalidate(list_box(), scene.surface_of(popup));
        open_branch();
    }
    // A parent remains interactive while its child is open. Delay lateral
    // row changes briefly to allow a diagonal move into a tall submenu.
    bool route_branch(const Event& e) {
        if (!menu || menu->parents.empty() || list_touch.active)
            return false;
        if (list_box().contains(e.position))
            return false;
        for (std::size_t n = menu->parents.size(); n-- > 0;) {
            const auto& level = menu->parents[n];
            if (!level.rect.contains(e.position))
                continue;
            auto index = level.first + std::size_t((e.position.y - level.rect.y + level.offset) / row_height);
            if (e.type == Input::Move && e.device == Device::Mouse) {
                if (index == level.choice)
                    menu->hover.reset();
                else
                    hover_menu(n, index);
                return true;
            }
            if (e.type == Input::Down || e.type == Input::Wheel || e.type == Input::Pan) {
                while (menu->parents.size() > n)
                    parent_menu();
                return false;
            }
            return true;
        }
        return false;
    }
    PopoverPlacement anchor_menu() const {
        auto b=box(popup);
        const auto viewport=menu_viewport();
        const auto& w=get(popup);
        float width=std::max(150.f,b.w);
        for(auto& label:w.items) {
            auto chars=std::ranges::count_if(label,[](unsigned char c){return (c&192)!=128;});
            width=std::max(width,34.f+(w.swatches.empty()?0:22)+chars*w.font_size);
        }
        const float desired=row_height*w.items.size();
        auto result=place_popover(b,{width,desired},viewport);
        if (result.body.h>=row_height && result.body.h<desired) {
            auto whole=std::floor(result.body.h/row_height)*row_height;
            result=place_popover(b,{width,whole},viewport);
        } else if (result.body.h<row_height) {
            result.body.y=viewport.y;
            result.body.h=std::min(viewport.h,row_height);
            result.tip={};
        }
        return result;
    }
    float list_position() const {return row_height*first_row+list_offset;}
    void pan_list(float scroll,Rect r) {
        auto position=std::clamp(scroll,0.f,std::max(0.f,row_height*list_size()-r.h));
        first_row=std::size_t(position/row_height);
        list_offset=position-first_row*row_height;
        invalidate(r,scene.surface_of(popup));
    }
    Rect list_thumb(Rect r) const {
        float total=row_height*list_size();
        if(total<=r.h || r.empty())return {};
        const auto height=std::min(r.h,std::max(18.f,r.h*r.h/total));
        auto y=r.y+(r.h-height)*list_position()/(total-r.h);
        return {r.x+r.w-9,y,6,height};
    }
    void reveal() {
        list_offset=0;
        const auto rows = std::max(std::size_t{1}, std::size_t(list_box().h / row_height));
        if (choice < first_row)
            first_row = choice;
        else if (choice - first_row >= rows)
            first_row = choice - rows + 1;
    }
    void choose(const Event& e) {
        if (menu) {
            if (choice >= list_size() || !selectable(choice))
                return;
            auto& row = menu->rows[choice];
            if (!row.children.empty()) {
                open_branch();
                return;
            }
            auto action = row.action;
            auto invoke = std::move(menu->invoke);
            close_popup();
            if (invoke && !action.empty())
                invoke(action);
            return;
        }
        auto id = popup;
        close_popup();
        if (!exists(id) || choice >= get(id).items.size())
            return;
        scene.set_value(id, double(choice));
        emit(id, Input::Change, e);
    }
    void activate(Id id, const Event& e) {
        const auto& w = get(id);
        if (w.kind == Kind::Dropdown && !w.items.empty()) {
            popup = id;
            choice = std::size_t(w.value);
            first_row = 0;
            reveal();
            scene.invalidate_surface(scene.surface_of(popup));
        } else
            emit(id, Input::Action, e);
    }
    void slider(Id id, double t, const Event& e) {
        const auto& w = get(id);
        double v = std::lerp(w.minimum, w.maximum, std::clamp(t, 0., 1.));
        if (v == w.value)
            return;
        scene.set_value(id, v);
        emit(id, Input::Change, e);
    }
    bool keyboard(const Event& e) {
        if (e.type == Input::KeyUp) {
            if (focus)
                notify(focus, e);
            return focus != 0;
        }
        if (popup) {
            if (menu)
                menu->hover.reset();
            if (e.key == Key::Escape) {
                if (menu && !menu->parents.empty())
                    parent_menu();
                else
                    close_popup();
                return true;
            }
            if (e.key == Key::Return || e.key == Key::Space) {
                choose(e);
                return true;
            }
            if (menu && e.key == Key::Left) {
                parent_menu();
                return true;
            }
            if (menu && e.key == Key::Right && !menu->rows[choice].children.empty()) {
                choose(e);
                return true;
            }
            if (e.key == Key::Up || e.key == Key::Down) {
                for (auto i=choice; e.key==Key::Up ? i>0 : i+1<list_size();) {
                    if (e.key==Key::Up) --i; else ++i;
                    if (selectable(i)) {
                        choice=i;
                        break;
                    }
                }
            }
            reveal();
            invalidate(list_box(),scene.surface_of(popup));
            return true;
        }
        if (focus && get(focus).capture_keys && e.type == Input::KeyDown) {
            notify(focus, e);
            return true;
        }
        if (e.key == Key::Tab) {
            move_focus(e.modifiers & Shift,e.surface);
            return true;
        }
        if (e.key == Key::Escape) {
            if (capture) {
                cancel();
                return true;
            }
            if (auto id = modal()) {
                emit(id, Input::Dismiss, e);
                return true;
            }
        }
        if (!focus)
            return modal() != 0;
        const auto id = focus;
        const auto& w = get(id);
        if (w.kind == Kind::TextField) {
            if (e.type == Input::Composition) {
                composition = e.text;
                refresh(id);
                return true;
            }
            if (e.key == Key('A') && (e.modifiers & (Command | Control))) {
                select_all = !w.text.empty();
                caret = w.text.size();
                refresh(id);
                return true;
            }
            auto prev = [&](std::size_t pos) {
                if (!pos)
                    return pos;
                --pos;
                while (pos && (static_cast<unsigned char>(w.text[pos]) & 0xc0) == 0x80)
                    --pos;
                return pos;
            };
            auto next = [&](std::size_t pos) {
                if (pos < w.text.size())
                    ++pos;
                while (pos < w.text.size() && (static_cast<unsigned char>(w.text[pos]) & 0xc0) == 0x80)
                    ++pos;
                return pos;
            };
            if (e.key == Key::Left || e.key == Key::Right || e.key == Key::Home || e.key == Key::End) {
                if (e.key == Key::Home || (e.key == Key::Left && select_all))
                    caret = 0;
                else if (e.key == Key::End || (e.key == Key::Right && select_all))
                    caret = w.text.size();
                else
                    caret = e.key == Key::Left ? prev(caret) : next(caret);
                composition.clear();
                select_all = false;
                refresh(id);
                return true;
            }
            if (e.type == Input::Text || e.key == Key::Backspace || e.key == Key::Delete) {
                auto text = w.text;
                auto pos = caret;
                if (select_all) {
                    text.clear();
                    pos = 0;
                }
                if (e.type == Input::Text) {
                    text.insert(pos, e.text);
                    pos += e.text.size();
                } else if (!select_all && e.key == Key::Backspace) {
                    auto start = prev(pos);
                    text.erase(start, pos - start);
                    pos = start;
                } else if (!select_all)
                    text.erase(pos, next(pos) - pos);
                const bool changed = w.text != text;
                composition.clear();
                select_all = false;
                scene.set_text(id, std::move(text));
                caret = pos;
                refresh(id);
                if (changed)
                    emit(id, Input::Change, e);
                return true;
            }
        }
        if (e.key == Key::Return || e.key == Key::Space) {
            if (w.kind == Kind::Button || w.kind == Kind::Dropdown) {
                if (!e.repeat)
                    activate(id, e);
                return true;
            }
        }
        if (w.kind == Kind::Slider &&
            (e.key == Key::Left || e.key == Key::Right || e.key == Key::Home || e.key == Key::End)) {
            double t = (w.value - w.minimum) / (w.maximum - w.minimum);
            slider(id, e.key == Key::Home ? 0 : e.key == Key::End ? 1 : t + (e.key == Key::Left ? -.01 : .01), e);
            return true;
        }
        notify(id, e);
        return true;
    }
};

Scene::Scene() : p_(std::make_unique<Impl>(*this)) {
}
Scene::~Scene() = default;
void Scene::resize(float w, float h, Id surface) {
    Rect r{0,0,w,h};
    validate(r);
    auto& output=p_->surfaces[surface];
    if (output.viewport==r)
        return;
    p_->positions_valid=false;
    if (p_->popup && surface_of(p_->popup) == surface)
        p_->close_popup();
    output.viewport = output.popup_area = r;
    output.damage.clear();
    output.lens_footprints.clear();
    invalidate_surface(surface);
    p_->reconcile();
}
void Scene::set_popup_area(Rect area, Id surface) {
    validate(area);
    auto& output = p_->surfaces.at(surface);
    area = area.clipped(output.viewport);
    if (area.empty())
        area = output.viewport;
    if (area == output.popup_area)
        return;
    if (p_->popup && surface_of(p_->popup) == surface)
        p_->close_popup();
    output.popup_area = area;
}
Rect Scene::viewport(Id surface) const {
    return p_->surfaces.at(surface).viewport;
}
Id Scene::surface_of(Id id) const {
    if(!id)return 0;
    if(auto* pos=p_->positioned(id))return pos->surface;
    while (auto parent=get(id).parent)
        id=parent;
    return get(id).surface;
}
void Scene::release_surface(Id surface) {
    if (!surface) return;
    if (p_->touches.surface == surface) {
        p_->emit_contacts(Input::Cancel);
        p_->touches = {};
    }
    std::vector<Id> roots;
    for (const auto& [id,n]:p_->nodes)
        if(!n.w.parent && n.w.surface==surface) roots.push_back(id);
    for(auto root:roots)remove(root);
    p_->surfaces.erase(surface);
    p_->positions_valid=false;
}
void Scene::set_theme(Theme t) {
    if (t != p_->theme) {
        p_->theme = t;
        invalidate();
    }
}
Theme Scene::theme() const {
    return p_->theme;
}
Glass Scene::glass() const {
    return p_->optics;
}
void Scene::set_glass_tint(std::optional<Color> tint) {
    if (p_->glass_tint != tint) {
        p_->glass_tint = tint;
        invalidate();
    }
}
void Scene::set_glass(Glass g) {
    (void)trace(g, 0, g.index);
    if (p_->optics != g) {
        p_->optics = g;
        invalidate();
    }
}
bool Scene::contains(Id id) const {
    return p_->exists(id);
}
const Widget& Scene::get(Id id) const {
    return p_->get(id);
}
Rect Scene::bounds(Id id) const {
    return p_->box(id);
}
Id Scene::focused() const {
    return p_->focus;
}
bool Scene::contacts_active() const {
    return p_->capture || p_->auxiliary || !p_->touches.fingers.empty();
}
bool Scene::mouse_captured() const {
    return p_->capture && p_->device == Device::Mouse;
}
Id Scene::captured() const {
    return p_->capture ? p_->capture : p_->auxiliary;
}
Id Scene::modal() const {
    return p_->modal();
}
void Scene::context_menu(Id owner, Point anchor, std::vector<MenuItem> rows,
                         std::function<void(std::string_view)> invoke) {
    if (!owner || !p_->enabled(owner) || rows.empty() || !std::isfinite(anchor.x) || !std::isfinite(anchor.y))
        return;
    p_->cancel_auxiliary();
    auto instance = p_->instance(owner);
    dismiss();
    if (p_->capture)
        p_->cancel();
    if (instance != p_->instance(owner))
        return;
    p_->menu = std::make_unique<Impl::Context>(Impl::Context{anchor, std::move(rows), {}, {}, {}, std::move(invoke)});
    p_->popup = owner;
    auto& box = p_->menu->rect = p_->menu_size(p_->menu->rows);
    const auto area = p_->menu_viewport();
    box.x =
        std::clamp(anchor.x + box.w > area.x + area.w ? anchor.x - box.w : anchor.x, area.x, area.x + (area.w - box.w));
    box.y =
        std::clamp(anchor.y + box.h > area.y + area.h ? anchor.y - box.h : anchor.y, area.y, area.y + (area.h - box.h));
    p_->first_choice();
    invalidate_surface(surface_of(owner));
}
Rect Scene::popup_bounds() const {
    return p_->popup?p_->list_box():Rect{};
}
Id Scene::popup() const {
    return p_->popup;
}
void Scene::claim_drag() {
    if (!p_->capture || p_->scrolling || p_->drag.active) return;
    p_->hold.reset();
    p_->drag = {};
}
bool Scene::transfer_drag(Id ancestor) {
    auto& state = *p_;
    const auto child = state.capture;
    if (!child || !ancestor || child == ancestor || state.scrolling || state.drag.active ||
        !state.inside(child, ancestor) || !state.enabled(ancestor))
        return false;
    const auto& target = state.get(ancestor);
    if (!target.on_event || (target.kind != Kind::Group && target.kind != Kind::Panel && target.kind != Kind::Canvas))
        return false;
    claim_drag();
    state.choice_drag = {};
    state.pen_tap = {};
    state.capture = ancestor;
    state.refresh_contact(child);
    state.refresh_contact(ancestor);
    return true;
}
void Scene::cancel_context_press() {
    p_->hold.reset();
}
void Scene::cancel_capture() {
    p_->cancel_auxiliary();
    p_->emit_contacts(Input::Cancel);
    p_->touches = {};
    p_->cancel();
}
void Scene::dismiss() {
    p_->close_tip();
    p_->close_popup();
}
void Scene::focus(Id id) {
    if (id && (!p_->enabled(id) || !focusable(get(id).kind)))
        return;
    p_->change_focus(id);
}
void Scene::put(Widget w) {
    validate(w.bounds);
    validate(w.paint_extent);
    if ((w.surface && w.parent) || !p_->surfaces.contains(w.surface))
        throw std::invalid_argument("Unknown surface or duplicate surface owner");
    if (!w.id || (w.parent && !contains(w.parent)) || p_->inside(w.parent, w.id))
        throw std::invalid_argument("Invalid panel parent or widget identity");
    if ((w.kind == Kind::Modal && w.parent) || !std::isfinite(w.minimum) || !std::isfinite(w.maximum) ||
        w.minimum > w.maximum || (w.kind == Kind::Slider && w.minimum == w.maximum))
        throw std::invalid_argument("Invalid modal parent or control range");
    w.value = clamp_value(w, w.value);
    const auto id = w.id;
    if (contains(id)) {
        p_->refresh(id);
        if (get(id).kind == Kind::Modal)
            invalidate();
    }
    if (p_->popup == id)
        p_->close_popup();
    if (p_->auxiliary == id) p_->cancel_auxiliary();
    if (p_->capture == id)
        p_->cancel();
    if (w.parent && !contains(w.parent))
        return;
    p_->positions_valid = false;
    p_->links_valid=false;
    auto& node = p_->nodes[id];
    node.instance = ++p_->serial;
    if (!node.order)
        node.order = node.instance;
    if (w.kind != node.w.kind)
        node.content_height = node.scroll = node.step = 0;
    node.w = std::move(w);
    node.scroll = std::min(node.scroll, node.range());
    if (p_->focus == id) {
        p_->caret = node.w.text.size();
        p_->select_all = false;
        p_->composition.clear();
    }
    if (node.w.kind == Kind::Modal)
        invalidate();
    else
        p_->refresh(id);
    p_->reconcile();
}
void Scene::remove(Id id) {
    if (id && p_->auxiliary && p_->inside(p_->auxiliary,id)) p_->cancel_auxiliary();
    if (!id || !contains(id))
        return;
    std::vector<Id> subtree;
    for (const auto& [k, _] : p_->nodes)
        if (p_->inside(k, id))
            subtree.push_back(k);
    const auto captured = p_->capture, focused = p_->focus;
    const auto cancel = p_->inside(captured, id) ? get(captured).on_event : decltype(Widget::on_event){};
    const auto blur = p_->inside(focused, id) ? get(focused).on_event : decltype(Widget::on_event){};
    if (get(id).kind == Kind::Modal)
        invalidate();
    else
        p_->refresh(id);
    if (p_->inside(p_->popup, id))
        p_->close_popup();
    if (p_->inside(p_->tip, id))
        p_->close_tip();
    if (p_->inside(p_->hover, id))
        p_->hover = 0;
    if (p_->inside(captured, id)) {
        p_->capture = 0;
        p_->scrolling = false;
    }
    if (p_->inside(focused, id)) {
        p_->focus = 0;
        p_->composition.clear();
    }
    p_->positions_valid = false;
    p_->links_valid=false;
    for (auto k : subtree)
        p_->nodes.erase(k);
    // Detach the entire subtree before callbacks. A callback may construct
    // new widgets with the same IDs, or change focus to another panel.
    Event e{};
    e.type = Input::Cancel;
    e.device = p_->device;
    e.pointer = p_->pointer;
    e.position = p_->mouse;
    if (cancel)
        cancel(*this, captured, e);
    if (blur) {
        e.type = Input::Blur;
        blur(*this, focused, e);
    }
}
void Scene::clear() {
    p_->cancel_auxiliary();
    auto captured = p_->capture, focused = p_->focus;
    auto cancel = captured ? get(captured).on_event : decltype(Widget::on_event){};
    auto blur = focused ? get(focused).on_event : decltype(Widget::on_event){};
    p_->positions_valid = false;
    p_->hold.reset();
    p_->menu.reset();
    p_->links_valid=false;
    p_->nodes.clear();
    p_->composition.clear();
    p_->focus = p_->capture = p_->popup = p_->tip = p_->hover = 0;
    p_->scrolling = false;
    p_->drag = {};
    p_->list_touch = {};
    p_->choice_drag={};p_->list_offset=0;p_->wheel_owner=0;
    invalidate();
    Event e{};
    e.type = Input::Cancel;
    e.device = p_->device;
    e.pointer = p_->pointer;
    e.position = p_->mouse;
    if (cancel)
        cancel(*this, captured, e);
    if (blur) {
        e.type = Input::Blur;
        blur(*this, focused, e);
    }
}
void Scene::set_bounds(Id id, Rect r) {
    validate(r);
    auto& w = p_->get(id);
    if (w.bounds == r)
        return;
    dismiss();
    if (w.kind == Kind::Modal)
        invalidate();
    else
        p_->refresh(id);
    p_->positions_valid = false;
    w.bounds = r;
    auto& n = p_->nodes.at(id);
    n.scroll = std::min(n.scroll, n.range());
    p_->refresh(id);
    p_->reconcile();
}
void Scene::set_vertical_scroll(Id id, float content_height, float offset, float step) {
    auto& node = p_->nodes.at(id);
    if ((node.w.kind != Kind::Panel && node.w.kind != Kind::Group) || !std::isfinite(content_height) ||
        content_height < 0 || !std::isfinite(offset) || !std::isfinite(step) || step <= 0)
        throw std::invalid_argument("Invalid vertical scroll configuration");
    node.step = step;
    const bool changed = node.content_height != content_height;
    p_->positions_valid = false;
    node.content_height = content_height;
    if (!p_->scroll(id, offset) && changed) {
        p_->refresh(id);
        p_->reconcile();
    }
}
float Scene::scroll_y(Id id) const {
    return p_->nodes.at(id).scroll;
}
void Scene::set_text(Id id, std::string t) {
    auto& w = p_->get(id);
    if (w.text != t) {
        w.text = std::move(t);
        if (p_->focus == id) {
            p_->caret = w.text.size();
            p_->select_all = false;
            p_->composition.clear();
        }
        invalidate(id);
    }
}
void Scene::set_value(Id id, double v) {
    auto& w = p_->get(id);
    v = clamp_value(w, v);
    if (w.value != v) {
        w.value = v;
        invalidate(id);
    }
}
void Scene::set_visible(Id id, bool show) {
    auto& w = p_->get(id);
    if (w.visible == show)
        return;
    if (w.kind == Kind::Modal)
        invalidate();
    else
        p_->refresh(id);
    p_->positions_valid = false;
    p_->links_valid=false;
    w.visible = show;
    p_->refresh(id);
    p_->reconcile();
}
void Scene::set_enabled(Id id, bool on) {
    auto& w = p_->get(id);
    if (w.enabled != on) {
        p_->positions_valid = false;
        w.enabled = on;
        invalidate(id);
        p_->reconcile();
    }
}
void Scene::set_selected(Id id, bool on) {
    auto& w = p_->get(id);
    if (w.selected != on) {
        w.selected = on;
        invalidate(id);
    }
}
void Scene::raise(Id id) {
    p_->positions_valid = false;
    p_->links_valid=false;
    p_->nodes.at(id).order = ++p_->serial;
    invalidate(id);
    p_->reconcile();
}
void Scene::invalidate() {
    for(const auto& [id,output]:p_->surfaces)
        p_->invalidate(output.viewport,id);
}
void Scene::invalidate_surface(Id id) {
    p_->invalidate(viewport(id),id);
}
void Scene::invalidate_surface(Id id, Rect region) {
    validate(region);
    p_->invalidate(region.clipped(viewport(id)), id);
}
void Scene::invalidate(Id id) {
    p_->refresh(id);
}
void Scene::invalidate(Id id, Rect local) {
    validate(local);
    auto b = bounds(id);
    local.x += b.x;
    local.y += b.y;
    p_->invalidate(local.clipped(p_->paint_clip(id, p_->clip(id))), surface_of(id));
}
bool Scene::dirty(Id surface) const {
    return !p_->surfaces.at(surface).damage.empty();
}
Id Scene::hit(Point pos, Id surface) const {
    const auto& ordered = p_->ordered();
    for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) {
        if (it->surface!=surface) continue;
        const auto& w = get(it->id);
        if (w.kind == Kind::Modal)
            return it->id;
        if ((w.kind == Kind::Group && p_->nodes.at(it->id).range() == 0) || w.kind == Kind::Label)
            continue;
        if (it->clip.contains(pos) && (!w.hit_test || w.hit_test(pos, it->box)))
            return it->enabled ? it->id : 0;
    }
    return 0;
}

std::vector<AccessibleItem> Scene::accessibility() const {
    auto modal = p_->modal();
    std::vector<AccessibleItem> items;
    for (auto& entry : p_->ordered()) {
        if (!p_->inside(entry.id, modal))
            continue;
        const auto& w = get(entry.id);
        if (w.kind == Kind::Group || w.kind == Kind::Panel || w.kind == Kind::Modal)
            continue;
        std::string title = !w.accessible_name.empty() ? w.accessible_name : !w.tip.empty() ? w.tip : w.text;
        if (title.empty() && w.kind == Kind::Dropdown && w.value >= 0 && w.value < w.items.size())
            title = w.items[std::size_t(w.value)];
        if (title.empty())
            continue;
        auto area = entry.clip;
        if (!w.accessible_content.empty()) {
            auto b = w.accessible_content;
            b.x += entry.box.x;
            b.y += entry.box.y;
            area = area.clipped(b);
        }
        if (area.empty())
            continue;
        auto& item =
            items.emplace_back(AccessibleItem{entry.id, w.kind, area, title, {}, entry.enabled, w.selected});
        if (w.kind == Kind::Slider)
            item.value = std::to_string(w.value);
        else if (w.kind == Kind::TextField)
            item.value = w.text;
        else if (w.kind == Kind::Dropdown && w.value >= 0 && w.value < w.items.size())
            item.value = w.items[std::size_t(w.value)];
    }
    return items;
}
bool Scene::accessible_action(Id id, int direction) {
    if (!contains(id) || !p_->enabled(id) || captured())
        return false;
    auto kind = get(id).kind;
    if (kind == Kind::TextField) {
        focus(id);
        return true;
    }
    if (kind == Kind::Button || kind == Kind::Dropdown) {
        Event action{};
        action.type = Input::Action;
        action.device = Device::Keyboard;
        p_->activate(id, action);
        return true;
    }
    if (kind == Kind::Slider && direction) {
        focus(id);
        Event key{};
        key.type = Input::KeyDown;
        key.device = Device::Keyboard;
        key.key = direction > 0 ? Key::Right : Key::Left;
        return dispatch(key);
    }
    return false;
}
void Scene::on_input(std::function<bool(const Event&)> callback) {
    p_->input = std::move(callback);
}
void Scene::on_touch_gesture(std::function<bool(const TouchGesture&)> callback) {
    p_->emit_contacts(Input::Cancel);
    p_->touches = {};
    p_->multi = std::move(callback);
}
void Scene::set_touch_enabled(bool enabled) {
    if (p_->touch_enabled == enabled)
        return;
    p_->touch_enabled = enabled;
    p_->emit_contacts(Input::Cancel);
    p_->touches = {};
    if (!enabled) p_->cancel_auxiliary();
    if (!enabled && p_->capture && p_->device == Device::Touch)
        p_->cancel();
}
bool Scene::touch_enabled() const {
    return p_->touch_enabled;
}
void Scene::prefer_pen(bool enabled) {
    p_->pen_first = enabled;
}
void Scene::on_multi_tap(std::function<void(unsigned)> callback, TapOptions options) {
    if (options.duration.count() <= 0 || !std::isfinite(options.travel) || options.travel <= 0)
        throw std::invalid_argument("Invalid gesture options");
    p_->touches = {};
    p_->tap = std::move(callback);
    p_->tap_options = options;
}
bool Scene::dispatch(const Event& e) {
    auto& p = *p_;
    if (e.type==Input::WindowBlur || e.type==Input::Cancel || e.type==Input::Down) {
        p.wheel_stamp=0;
        p.wheel_owner=0;
        p.page_scroll=false;
    }
    if (e.type==Input::WindowBlur || e.type==Input::Cancel ||
        (e.type==Input::Down && e.device!=Device::Pen && e.device!=Device::Eraser))
        p.pen_tap={};
    if (p.input && p.input(e))
        return true;
    if (e.type == Input::WindowBlur) {
        p.active = false;
        dismiss();
        cancel_capture();
        p.change_focus(0);
        p.refresh_contact(p.hover);
        p.hover = 0;
        return true;
    }
    if (e.type == Input::WindowFocus) {
        p.active = true;
        return true;
    }
    if (!p.active)
        return false;
    if (!p.surfaces.contains(e.surface))
        return false;
    // Proximity can change without a contact, or without any subsequent
    // motion at all. Never treat returning to the tablet as a pen press.
    if (e.type == Input::ProximityOut) {
        auto matches = [&](Device device, std::uint64_t pointer) {
            return (device == Device::Pen || device == Device::Eraser) && pointer == e.pointer;
        };
        if (p.capture && matches(p.device, p.pointer))
            p.cancel();
        if (p.hover && matches(p.hover_device, p.hover_pointer)) {
            auto old = std::exchange(p.hover, 0);
            p.close_tip();
            p.refresh_contact(old);
            p.emit(old, Input::Leave, e);
        }
        return true;
    }
    if (e.type == Input::ProximityIn) {
        if (p.capture)
            return false;
        Event move = e;
        move.type = Input::Move;
        move.pressed = false;
        move.pressure = 0;
        move.buttons = 0;
        return dispatch(move);
    }
    if (e.type == Input::KeyDown || e.type == Input::KeyUp || e.type == Input::Text ||
        e.type == Input::Composition) {
        p.close_tip();
        return p.keyboard(e);
    }
    if (!p.touch_enabled && e.device == Device::Touch)
        return false;
    // A direct contact never hovers. Clear the previous pointer before
    // scroll, pinch and popup paths can consume the rest of the sequence.
    if (e.type == Input::Down || e.type == Input::Up || e.type == Input::Cancel ||
        e.type == Input::Wheel || e.type == Input::Pan) {
        p.tip_armed = false;
        p.close_tip();
    }
    if (e.device==Device::Touch && (e.type==Input::Down || e.type==Input::Move ||
                                     e.type==Input::Up || e.type==Input::Cancel)) {
        if(p.auxiliary) {
            if(p.held_contact.pointer!=e.pointer || p.held_contact.surface!=e.surface)return true;
            const auto id=p.auxiliary;
            if(e.type==Input::Down)return true;
            p.held_contact=e;
            if(e.type==Input::Up || e.type==Input::Cancel)p.auxiliary=0;
            p.emit(id,e.type,e);
            return true;
        }
        if(e.type==Input::Down && !p.capture && !p.popup && p.touches.fingers.empty()) {
            const auto id=hit(e.position,e.surface);
            if(id && p.enabled(id) && get(id).kind==Kind::Canvas && get(id).independent_touch) {
                p.auxiliary=id;
                p.held_contact=e;
                p.emit(id,Input::Down,e);
                return true;
            }
        }
    }
    if (e.device == Device::Touch && e.type == Input::Down && p.hover && !p.capture) {
        const auto old = std::exchange(p.hover, 0);
        p.refresh_contact(old);
        p.emit(old, Input::Leave, e);
    }
    if (p.pen_first && e.type == Input::Down && (e.device == Device::Pen || e.device == Device::Eraser)) {
        p.emit_contacts(Input::Cancel);
        p.touches = {};
        if (p.capture && p.device == Device::Touch)
            p.cancel();
    }
    if ((p.tap || p.multi) && e.device == Device::Touch &&
        (e.type == Input::Down || e.type == Input::Move || e.type == Input::Up || e.type == Input::Cancel)) {
        if (p.capture && p.device != Device::Touch)
            return false;
        auto& g = p.touches;
        if (!g.fingers.empty() && g.surface != e.surface)
            return false;
        if (e.type == Input::Down) {
            if (g.fingers.empty()) {
                g = {};
                g.surface = e.surface;
            }
            if (!g.fingers.emplace(e.pointer, e.position).second)
                return true;
            // A pinch can continue after one finger is lifted and replaced.
            // Rebase the transform on the remaining finger's current position,
            // without treating that change of contacts as another tap.
            if (g.ended || !g.total) {
                g.rejected |= g.ended;
                g.ended = false;
                g.start = std::chrono::steady_clock::now();
                g.start_ns = e.time_ns;
            }
            g.time_ns = e.time_ns;
            g.positions[e.pointer] = e.position;
            ++g.total;
            g.peak = std::max(g.peak, unsigned(g.fingers.size()));
            if (g.total == 2)
                p.cancel();
            if (g.total >= 2) {
                // A finger may have moved before its partner arrived. Start
                // the new transform from both current positions.
                g.fingers = g.positions;
                p.emit_contacts(Input::Down);
            }
        } else {
            auto it = g.fingers.find(e.pointer);
            if (it == g.fingers.end())
                return false;
            g.time_ns = e.time_ns;
            if (e.type == Input::Cancel ||
                std::hypot(e.position.x - it->second.x, e.position.y - it->second.y) > p.tap_options.travel)
                g.rejected = true;
            g.positions[e.pointer] = e.position;
            p.emit_contacts(e.type);
            if (e.type != Input::Move) {
                g.fingers.erase(e.pointer);
                g.positions.erase(e.pointer);
            }
        }
        const bool multi = g.total > 1;
        if (g.fingers.empty()) {
            const bool accept = multi && !g.rejected && g.total == g.peak && g.elapsed() <= p.tap_options.duration;
            const auto count = g.peak;
            g = {};
            if (accept && p.tap) {
                auto fn = p.tap;
                fn(count);
            }
        }
        if (multi)
            return true;
    }
    if (p.capture && (p.device != e.device || p.pointer != e.pointer))
        return false;
    if (p.capture && e.device == Device::Mouse && e.type == Input::Up && p.mouse_button != e.button)
        return false;
    p.mouse = e.position;
    if (p.hold && (e.type==Input::Up || e.type==Input::Cancel ||
        std::hypot(p.hold->down.position.x-e.position.x,p.hold->down.position.y-e.position.y) > p.tap_options.travel))
        p.hold.reset();
    if (e.type == Input::Cancel) {
        p.cancel();
        dismiss();
        return true;
    }
    if (const auto modal = p.modal(); modal && surface_of(modal) != e.surface) {
        // Dismiss a transient inspector on another surface without delivering
        // the same press to a drawing behind it.
        if (e.type == Input::Down && !p.capture && get(modal).plain)
            p.emit(modal, Input::Dismiss, e);
        return true;
    }
    if (p.popup && surface_of(p.popup)!=e.surface) {
        if (e.type==Input::Down) p.close_popup();
        else return true;
    }
    if (p.popup) {
        if (p.route_branch(e))
            return true;
        const auto r = p.list_box();
        if (p.menu && (e.type != Input::Move || !r.contains(e.position)))
            p.menu->hover.reset();
        const auto n = p.list_size();
        if (e.type==Input::Wheel || e.type==Input::Pan) {
            p.pan_list(p.list_position()-e.wheel.y*(e.type==Input::Wheel?row_height:1.f),r);
            return true;
        }
        bool touch_select=false;
        const bool direct=e.device==Device::Touch || e.device==Device::Pen || e.device==Device::Eraser;
        auto& touch=p.list_touch;
        if (touch.active && (touch.device!=e.device || touch.pointer!=e.pointer))return true;
        if (e.type==Input::Down && r.contains(e.position)) {
            auto thumb=p.list_thumb(r);
            const bool on_thumb=!thumb.empty() && thumb.inset(-5).contains(e.position);
            if (direct || on_thumb)
                touch={e.position.y,p.list_position(),true,on_thumb,e.device,e.pointer,on_thumb};
        }
        if (touch.active && (e.type==Input::Move || e.type==Input::Up)) {
            auto dy=touch.start-e.position.y;
            if(std::abs(dy)>7)touch.dragging=true;
            if(touch.dragging) {
                if(touch.thumb) {
                    const auto range=r.h-p.list_thumb(r).h;
                    if(range>0)dy*=-(n*row_height-r.h)/range;
                }
                p.pan_list(touch.offset+dy,r);
                if(e.type==Input::Up)touch={};
                return true;
            }
            if(e.type==Input::Up) {touch_select=true;touch={};}
        }
        if (r.contains(e.position)) {
            auto index = p.first_row + std::size_t((e.position.y - r.y + p.list_offset) / row_height);
            if (index < n) {
                if (p.choice != index) {
                    p.choice = index;
                    p.invalidate(r,e.surface);
                }
                if (p.menu && e.type == Input::Move && !direct && !touch.active) {
                    if (p.selectable(index) && !p.menu->rows[index].children.empty())
                        p.hover_menu(p.menu->parents.size(), index);
                    else
                        p.menu->hover.reset();
                }
                if (touch_select || (e.type == Input::Down && !direct && !touch.active))
                    p.choose(e);
            }
        } else if (e.type == Input::Down)
            p.close_popup();
        return true;
    }
    if(!p.capture && (e.type==Input::Wheel || e.type==Input::Pan)) {
        // Momentum may carry a different closed dropdown under a stationary
        // pointer at every tick. Retain the scroll intent across relayouts.
        const auto now=Impl::PenTap::stamp(e);
        if(!p.wheel_stamp || now<p.wheel_stamp || now-p.wheel_stamp>280000000 ||
           p.wheel_surface!=e.surface || p.wheel_device!=e.device) {
            p.page_scroll=false;
            p.wheel_owner=0;
        }
        p.wheel_stamp=now;
        p.wheel_surface=e.surface;
        p.wheel_device=e.device;
        auto id=hit(e.position,e.surface);
        const bool choice=id && p.enabled(id) && get(id).kind==Kind::Dropdown &&
                          get(id).flip_choices && !get(id).items.empty();
        if(choice && !p.page_scroll) {
            if (p.wheel_owner!=id){p.wheel_owner=id;p.wheel_steps=0;}
            float delta=std::abs(e.wheel.y)>=std::abs(e.wheel.x)?-e.wheel.y:e.wheel.x;
            p.wheel_steps+=e.type==Input::Pan?delta/row_height:delta;
            auto steps=std::trunc(p.wheel_steps);
            if(steps) {
                p.wheel_steps-=steps;
                auto value=clamp_value(get(id),get(id).value+steps);
                if(value!=get(id).value){set_value(id,value);p.emit(id,Input::Change,e);}
            }
            return true;
        }
        p.wheel_owner=0;
        if(p.wheel(e)) {
            p.page_scroll=true;
            return true;
        }
        if(choice && p.page_scroll)
            return true;
    }
    if (p.capture && p.choice_drag.owner==p.capture && (e.type==Input::Move || e.type==Input::Up)) {
        auto& d=p.choice_drag;
        const auto dx=e.position.x-d.start.x,dy=e.position.y-d.start.y;
        if(!d.moved && std::hypot(dx,dy)>drag_threshold(e.device)) {
            d.moved=true;d.vertical=std::abs(dy)>std::abs(dx);
        }
        if (d.moved) {
            const auto distance=d.vertical?-dy:-dx;
            const auto amount=std::abs(distance)<=drag_threshold(e.device)?0.:std::copysign(std::max(1.f,std::round(std::abs(distance)/row_height)),distance);
            d.next=std::size_t(clamp_value(get(d.owner),double(d.first)+amount));
            p.refresh(d.owner);
            if (e.type==Input::Up) {
                auto end=std::exchange(d,{});
                p.capture=0;
                if (end.first!=end.next){set_value(end.owner,double(end.next));p.emit(end.owner,Input::Change,e);}
                else p.notify(end.owner,e);
            }
            return true;
        }
        if (e.type==Input::Up)d={};
    }
    if (p.scroll_touch(e))
        return true;
    if (p.capture && p.scrolling) {
        if (e.type == Input::Up) {
            p.scrolling = false;
            p.capture = 0;
        } else if (e.type == Input::Move)
            p.drag_thumb(p.capture, e.position.y);
        return true;
    }
    auto target = hit(e.position,e.surface);
    if (!target && e.type == Input::Down && p.drag.host)
        target = p.drag.host;
    const auto hit_instance = p.instance(target);
    if (e.device != Device::Touch && !p.capture &&
        (e.type == Input::Move || e.type == Input::PenAxis || e.type == Input::Down)) {
        const bool hovering = e.type != Input::Down && !e.pressed && !e.buttons;
        if (hovering && (!p.tip_armed || target != p.hover || p.hover_device != e.device ||
                         p.hover_pointer != e.pointer))
            p.hover_since = std::chrono::steady_clock::now();
        p.tip_armed = hovering;
        p.hover_device = e.device;
        p.hover_pointer = e.pointer;
        if (target != p.hover) {
            auto old = p.hover;
            p.hover = target;
            p.close_tip();
            p.refresh_contact(old);
            p.refresh_contact(target);
            if (old)
                p.emit(old, Input::Leave, e);
            if (p.hover == target && target && p.instance(target) == hit_instance)
                p.emit(target, Input::Enter, e);
            if (p.instance(target) != hit_instance)
                return true;
        }
    } else
        p.close_tip();
    if (e.type == Input::Down) {
        if (p.capture)
            return true;
        if (!target) {
            focus(0);
            return p.modal() != 0;
        }
        if (focusable(get(target).kind) && !(p.drag.host && get(target).kind == Kind::TextField))
            focus(target);
        if (p.instance(target) != hit_instance || !p.enabled(target))
            return true;
        if (get(target).context_menu && e.device==Device::Mouse && e.button==3) {
            p.drag = {};
            p.emit(target,Input::Context,e);
            return true;
        }
        p.mouse_button = e.button;
        p.capture = target;
        p.pointer = e.pointer;
        p.device = e.device;
        if (get(target).kind==Kind::Dropdown && get(target).flip_choices && !get(target).items.empty() &&
            (e.device==Device::Touch || e.device==Device::Pen || e.device==Device::Eraser)) {
            auto value=std::size_t(get(target).value);
            p.choice_drag={target,e.position,value,value};
            p.drag={};
        }else p.choice_drag={};
        const auto thumb = p.thumb(target);
        if (!thumb.empty() && e.position.x >= thumb.x) {
            p.scrolling = true;
            p.grab = thumb.contains(e.position) ? e.position.y - thumb.y : thumb.h / 2;
            p.drag_thumb(target, e.position.y);
            return true;
        }
        if (get(target).context_menu && e.device==Device::Touch)
            p.hold = std::make_unique<Impl::Hold>(Impl::Hold{target,e,std::chrono::steady_clock::now()});
        p.refresh_contact(target);
    }
    auto id = p.capture ? p.capture : target;
    if (!id || !contains(id))
        return false;
    auto k = get(id).kind;
    const auto instance = p.instance(id);
    const bool pen=e.device==Device::Pen || e.device==Device::Eraser;
    std::optional<Event> contact;
    if(pen && p.capture==id && (e.type==Input::Down || e.type==Input::Up || e.type==Input::Move)) {
        const auto count=p.pen_tap.edge(id,e);
        if (e.type!=Input::Move && !e.clicks) {
            contact=e;
            contact->clicks=count;
        }
    }
    if (e.type == Input::Up) {
        const bool click = p.capture == id && id == target;
        if(pen&&!click)p.pen_tap={};
        if (click && e.device == Device::Touch && k == Kind::TextField)
            focus(id);
        if (click && e.device == Device::Touch && k == Kind::Slider) {
            auto r = bounds(id);
            p.slider(id, r.w > 16 ? (e.position.x - r.x - 8) / (r.w - 16) : (e.position.x - r.x) / r.w, e);
        }
        p.capture = 0;
        p.refresh_contact(id);
        p.notify(id, contact ? *contact : e);
        if (click && p.instance(id) == instance && p.enabled(id) && (k == Kind::Button || k == Kind::Dropdown))
            p.activate(id, contact ? *contact : e);
        return true;
    }
    if (k == Kind::Slider && p.capture && !p.drag.host && (e.type == Input::Down || e.type == Input::Move)) {
        const auto r = bounds(id);
        if (r.w > 16)
            p.slider(id, (e.position.x - r.x - 8) / (r.w - 16), e);
        else
            p.slider(id, (e.position.x - r.x) / r.w, e);
    }
    if (instance == p.instance(id))
        p.notify(id, contact ? *contact : e);
    return true;
}
void Scene::tick(std::chrono::steady_clock::time_point now) {
    auto& p = *p_;
    p.show_hover(now);
    if (p.hold && p.capture==p.hold->owner && !p.scrolling && !p.popup &&
        now-p.hold->since>=std::chrono::milliseconds(500)) {
        auto hold = std::move(p.hold);
        const auto version=p.instance(hold->owner);
        p.cancel();
        if (p.instance(hold->owner)==version)
            p.emit(hold->owner, Input::Context, hold->down);
    }
    if (p.tip_armed && !p.capture && p.touches.fingers.empty() && !p.popup && !p.tip &&
        p.hover && contains(p.hover) && !get(p.hover).tip.empty() &&
        now - p.hover_since >= std::chrono::milliseconds(500)) {
        p.tip = p.hover;
        invalidate();
    }
}
Frame Scene::paint(float scale, Id surface, bool system_glass) {
    return paint(scale, surface, system_glass, {});
}
Frame Scene::paint(float scale, Id surface, bool system_glass, Rect overlay) {
    validate(overlay);
    auto& p = *p_;
    auto& output=p.surfaces.at(surface);
    if (!std::isfinite(scale) || scale <= 0)
        throw std::invalid_argument("Invalid device scale");
    if (scale != output.scale) {
        output.scale = scale;
        invalidate_surface(surface);
    }
    Frame frame{};
    frame.viewport = output.viewport;
    frame.scale = scale;
    if (p.glass_tint)
        frame.panel_glass = PanelGlass{p.optics, *p.glass_tint, palette(p.theme).background};
    if (!dirty(surface))
        return frame;
    const auto order = p.ordered();
    // A lens depends on the layers below it. Recompose its complete sampling
    // footprint before copying the backdrop, including overlapping lenses.
    const auto snap = [scale](Rect r) {
        const float x = std::floor(r.x * scale), y = std::floor(r.y * scale);
        return Rect{x / scale,
                    y / scale,
                    (std::ceil((r.x + r.w) * scale) - x) / scale,
                    (std::ceil((r.y + r.h) * scale) - y) / scale};
    };
    if (system_glass) {
        // Recompose this one window from transparent pixels. Otherwise
        // consecutive source-over redraws would gradually obscure the desktop.
        frame.transparent=true;
        output.damage={frame.viewport};
    }
    auto incoming = std::exchange(output.damage, {});
    // Full repaints are an exact contract with new GPU targets. At a
    // fractional DPI, converting the whole viewport to pixels and back can
    // shrink it by one float step even though it covers every device pixel.
    for (Rect r : incoming)
        p.invalidate(r == frame.viewport ? frame.viewport : snap(r), surface);
    auto glass_regions = output.lens_footprints;
    overlay = overlay.clipped(frame.viewport);
    if (!overlay.empty())
        glass_regions.push_back(overlay);
    bool changed;
    do {
        changed = false;
        for (auto& r : glass_regions) {
            if (r.empty())
                continue;
            if (std::ranges::any_of(output.damage, [r](auto d) { return !d.clipped(r).empty(); })) {
                p.invalidate(r,surface);
                r = {};
                changed = true;
            }
        }
    } while (changed);
    frame.damage.swap(output.damage);
    if (!overlay.empty())
        glass_regions.pop_back();
    std::erase_if(glass_regions, [](Rect r) { return r.empty(); });
    const auto c = palette(theme());
    for (auto damaged : frame.damage) {
        Painter bg(frame, damaged);
        if (!system_glass)bg.box(damaged, c.background);
        for (const auto& item : order) {
            auto id = item.id;
            if (item.surface != surface || !contains(id))
                continue;
            auto clip = p.paint_clip(id, item.clip).clipped(damaged);
            if (clip.empty() && !item.modal)
                continue;
            const auto& w = get(id);
            if (w.kind == Kind::Modal && !w.plain)
                bg.box(damaged, Color::rgb(0x050814, .45f));
            if (clip.empty())
                continue;
            Painter paint(frame, clip);
            const auto r = item.box;
            const bool focused = id == p.focus;
            const bool hot = id == p.hover && item.enabled;
            const auto edge = focused ? c.accent : c.edge;
            auto ink = c.ink;
            if (!item.enabled)
                ink.a = .38f;
            const auto label = [&](Rect b, std::string_view title, Align align) {
                if (w.monochrome_ink)
                    paint.text(b, title, caption_ink(theme(), ink.a), w.font_size, align);
                else if (w.adaptive_ink)
                    paint.contrast_text(b, title, ink, w.font_size, align);
                else
                    paint.text(b, title, ink, w.font_size, align);
            };
            const auto pane = [&](Color fill) {
                if (w.control_glass && frame.panel_glass && !system_glass) {
                    paint.control(r, fill, w.radius, fill == c.accent || fill == c.hover, edge, focused ? 1.f : 0.f);
                    return;
                }
                const auto override_tint = w.translucent && p.glass_tint && fill != c.accent && fill != c.hover;
                if (override_tint)
                    fill = *p.glass_tint;
                if (w.translucent && (system_glass || (override_tint && fill.a >= 1))) {
                    if (!override_tint)
                        fill.a = w.kind == Kind::Button ? .38f : .25f;
                    paint.box(r,fill,w.radius);
                } else if (w.translucent) {
                    if (!override_tint)
                        fill.a = theme() == Theme::Light ? .46f : .53f;
                    paint.glass(
                        r, fill, w.radius, p.optics, w.glass_on_background ? c.background : Color{0, 0, 0, 0});
                } else
                    paint.box(r, fill, w.radius, edge, 1);
            };
            switch (w.kind) {
            case Kind::Panel:
            case Kind::Modal:
                pane(c.panel);
                break;
            case Kind::Label:
                label(r, w.text, w.align);
                break;
            case Kind::Button:
                if (w.selected || id == p.capture) {
                    pane(c.accent);
                    ink = c.on_accent;
                    if (!item.enabled)
                        ink.a = .45f;
                } else if (w.plain) {
                    if (w.translucent && hot)
                        pane(c.hover);
                    else if (hot && w.control_glass)
                        pane(c.hover);
                    else if (hot || focused)
                        paint.box(r, hot ? c.hover : Color{0, 0, 0, 0}, w.radius, c.accent, focused ? 1.5f : 0.f);
                } else
                    pane(hot ? c.hover : c.elevated);
                label(r.inset(3), w.text, Align::Center);
                break;
            case Kind::Slider: {
                if (w.plain)
                    break;
                float t = float((w.value - w.minimum) / (w.maximum - w.minimum));
                const float span = std::max(0.f, r.w - 16), y = r.y + r.h * .5f, x = r.x + std::min(8.f, r.w * .5f);
                paint.box({x, y - 2, span, 4}, c.edge, 2);
                // The first pixel is covered by the thumb at the minimum.
                // Keep one stable fill command while crossing that endpoint.
                paint.box({x, y - 2, std::min(span, std::max(span * t, 1.f / scale)), 4}, c.accent, 2);
                paint.box({x + t * span - 7, y - 7, 14, 14}, c.elevated, 7, focused ? c.ink : c.accent, 2);
                break;
            }
            case Kind::TextField: {
                auto shown = w.text;
                if (focused && p.select_all) {
                    pane(c.accent);
                    ink = c.on_accent;
                } else
                    pane(c.elevated);
                if (focused && (!p.select_all || !p.composition.empty())) {
                    if (p.select_all)
                        shown.clear();
                    shown.insert(std::min(p.caret, shown.size()), p.composition + "|");
                }
                label({r.x + 8, r.y, r.w - 16, r.h}, shown, Align::Left);
                break;
            }
            case Kind::Dropdown: {
                if (w.plain)break;
                pane(hot ? c.hover : c.elevated);
                auto index=p.choice_drag.owner==id?p.choice_drag.next:std::size_t(w.value);
                bool swatch=index<w.swatches.size();
                if(swatch){
                    auto side=std::max(1.f,std::min(r.h-10,r.w-22));
                    Rect chip{r.x+5,r.y+(r.h-side)*.5f,side,side};
                    paint.box(chip, w.swatches[index], 3, c.secondary, 1, w.swatch_color_space);
                    if(!w.swatches[index].a)paint.line({chip.x,chip.y+side},{chip.x+side,chip.y},c.secondary);
                }
                if(!w.swatch_only){
                    float pad=swatch?r.h:9;
                    label({r.x+pad,r.y,std::max(0.f,r.w-pad-22),r.h},index<w.items.size()?w.items[index]:w.text,Align::Left);
                }
                const float mx=r.x+r.w-12.5f,my=r.y+r.h*.5f;
                if(r.w>=22 && r.h>=16) {
                    auto mark=[&](float at,float direction) {
                        paint.line({mx-3.75f,at-1.6f*direction},{mx,at+1.6f*direction},ink,1.45f);
                        paint.line({mx,at+1.6f*direction},{mx+3.75f,at-1.6f*direction},ink,1.45f);
                    };
                    if(w.flip_choices) {
                        mark(my-4,-1);mark(my+4,1);
                    } else mark(my,p.popup==id?-1:1);
                }
                break;
            }
            case Kind::Canvas:
            case Kind::Group:
                break;
            }
            if (auto thumb = p.thumb(id); !thumb.empty()) {
                thumb.x += 3;
                thumb.w -= 6;
                paint.box(thumb, c.secondary, 2);
            }
            if (auto fn = w.paint)
                fn(paint, r);
        }
        if (p.popup && p.menu && surface_of(p.popup) == surface) {
            auto draw_menu = [&](const std::vector<MenuItem>& rows, Rect r, std::size_t first, float offset,
                                 std::size_t selected, bool parent, bool opens_left) {
                r = r.clipped(frame.viewport);
                if (r.empty())
                    return;
                bg.box({r.x + 1, r.y + 2, r.w, r.h}, Color::rgb(0x000000, .18f), 7);
                bg.box(r, c.elevated, 7, c.edge, 1);
                auto list = bg.clipped(r);
                for (std::size_t i = first; i < rows.size(); ++i) {
                    const float y = r.y + row_height * float(i - first) - offset;
                    if (y >= r.y + r.h)
                        break;
                    const auto& item = rows[i];
                    if (item.title.empty()) {
                        list.box({r.x + 8, y + row_height / 2, std::max(0.f, r.w - 16), 1}, c.edge);
                        continue;
                    }
                    const bool active = i == selected && item.enabled;
                    auto ink = active ? c.on_accent : item.enabled ? c.ink : c.secondary;
                    if (active)
                        list.box({r.x + 2, y + 2, std::max(0.f, r.w - 4), row_height - 4}, c.accent, 4);
                    if (item.selected)
                        list.text({r.x + 6, y, 16, row_height}, "✓", ink, 12);
                    bool branch = !item.children.empty() || (parent && i == selected);
                    std::string hint = branch ? (parent && i == selected && opens_left ? "‹" : "›") : item.shortcut;
                    auto trailing = std::min(r.w * .45f, float(hint.size()) * 8 + 8);
                    list.text({r.x + 23, y, std::max(0.f, r.w - 34 - trailing), row_height}, item.title, ink, 13);
                    list.text({r.x + r.w - 10 - trailing, y, trailing, row_height}, hint, ink, 12, Align::Right);
                }
                const float total = row_height * rows.size();
                if (total > r.h) {
                    float height = std::min(r.h, std::max(18.f, r.h * r.h / total));
                    float y = r.y + (r.h - height) * (row_height * first + offset) / (total - r.h);
                    list.box({r.x + r.w - 9, y, 6, height}, c.secondary, 3);
                }
            };
            const auto& parents = p.menu->parents;
            for (std::size_t n = 0; n < parents.size(); ++n) {
                auto& level = parents[n];
                auto child = (n + 1 < parents.size() ? parents[n + 1].rect : p.list_box());
                draw_menu(level.rows, level.rect, level.first, level.offset, level.choice, true,
                          child.x < level.rect.x);
            }
            draw_menu(p.menu->rows, p.list_box(), p.first_row, p.list_offset, p.choice, false, false);
        }
        if (p.popup && !p.menu && surface_of(p.popup) == surface) {
            auto r = p.list_box();
            bg.box(r,c.elevated,7,c.edge,1);
            if(!p.menu) {
                auto place=p.anchor_menu();
                auto tip=place.tip;
                if(tip!=Point{} && r.w>24) {
                    auto base=place.above?r.y+r.h:r.y;
                    for(int i=0;i<7;++i){
                        auto sign=place.above?1.f:-1.f;
                        bg.box({tip.x-7+i,base+sign*i-1,14.f-2*i,2},c.elevated);
                    }
                    bg.line({tip.x-7,base},tip,c.edge);bg.line(tip,{tip.x+7,base},c.edge);
                }
            }
            auto list = bg.clipped(r);
            const auto& w = get(p.popup);
            for (std::size_t i = p.first_row; i < p.list_size(); ++i) {
                const float y = r.y + row_height * float(i - p.first_row)-p.list_offset;
                if (y >= r.y + r.h)
                    break;
                bool active = i == p.choice && p.selectable(i);
                auto ink = active ? c.on_accent : p.selectable(i) ? c.ink : c.secondary;
                if (active)
                    list.box({r.x + 2, y + 2, r.w - 4, row_height - 4}, c.accent, 4);
                {
                    const bool swatch=i<w.swatches.size();
                    if(swatch) {
                        list.box({r.x + 7, y + 6, 18, 18}, w.swatches[i], 4, c.secondary, 1, w.swatch_color_space);
                        if(!w.swatches[i].a)list.line({r.x+7,y+24},{r.x+25,y+6},c.secondary);
                    }
                    const float pad=swatch?32.f:9.f;
                    list.text({r.x+pad,y,std::max(0.f,r.w-pad-13),row_height},w.items[i],ink,w.font_size);
                }
            }
            if(auto rail=p.list_thumb(r);!rail.empty())list.box(rail,c.secondary,3);
        }
        if (p.tip && surface_of(p.tip)==surface) {
            const auto& msg = get(p.tip).tip;
            const float w = std::min(frame.viewport.w, 20 + float(msg.size()) * 7);
            Rect r{std::min(p.mouse.x + 8, frame.viewport.w - w),
                   std::max(0.f, std::min(frame.viewport.h - 30, p.mouse.y + 18)),
                   w,
                   30};
            bg.box(r, c.ink, 5);
            bg.text(r.inset(5), msg, c.panel, 12, Align::Center);
        }
    }
    // Include lenses emitted by custom painters. A newly appearing lens
    // may need background pixels outside this frame's original invalidation.
    bool expand = false;
    std::vector<Impl::LensMargin> next;
    for (const auto& d : frame.draws)
        if (d.kind == Primitive::Glass && d.glass_base.a != 1) {
            auto matches = [&](const auto& entry) { return entry.scale == scale && entry.glass == d.glass; };
            auto entry = std::ranges::find_if(next, matches);
            if (entry == next.end()) {
                auto old = std::ranges::find_if(p.margins, matches);
                const float reach = old != p.margins.end()
                                        ? old->reach : bake(d.glass, scale).reach;
                next.push_back({d.glass, scale, reach});
                entry = std::prev(next.end());
            }
            const auto sampled = snap(detail::lens_footprint(d, entry->reach, scale)).clipped(frame.viewport);
            if (!std::ranges::any_of(frame.damage,
                                     [&](Rect r) { return r == frame.viewport || r.united(sampled) == r; }))
                expand = true;
            glass_regions.push_back(sampled);
        }
    if (!next.empty())
        p.margins.swap(next);
    output.lens_footprints.swap(glass_regions);
    if (expand) {
        invalidate_surface(surface);
        return paint(scale,surface,system_glass);
    }
    return frame;
}
} // namespace spiderui

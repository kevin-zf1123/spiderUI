#pragma once
#include "tablet_windows.hpp"
#include <spiderui/ui.hpp>
#include <SDL3/SDL.h>
#include <deque>
#include <map>
#include <optional>
#include <utility>

namespace spiderui::detail {
// Android pens can send side-button edges independently of tip contact.
// Keep the first button available for ordinary single presses.
struct StylusButtons {
    std::uint64_t pointer{}, last{};
    bool held{};
    std::optional<bool> gesture(const Event& event) {
        if (event.type == Input::WindowBlur ||
            (event.type == Input::ProximityOut && event.pointer == pointer)) {
            *this = {};
            return {};
        }
        if (event.type != Input::PenButton || event.device != Device::Pen)
            return {};
        if (event.button == 2 && event.pressed) {
            *this = {};
            return true;
        }
        if (event.button != 1)
            return {};
        if (pointer != event.pointer)
            *this = {event.pointer};
        if (held == event.pressed)
            return {};
        held = event.pressed;
        if (!held)
            return {};
        if (last && event.time_ns >= last && event.time_ns - last <= 380000000) {
            last = 0;
            return false;
        }
        last = event.time_ns;
        return {};
    }
};

// Switching between a palette and the document is one interaction. AppKit
// asks the destination view about the first click before SDL dispatches the
// focus change. Leave the application's activation policy alone outside it.
class WorkspaceClicks {
    bool active_{}, installed_{};

public:
    void update(bool within_workspace) {
        if (active_ == within_workspace)
            return;
        active_ = within_workspace;
        if (active_) {
            if (!SDL_GetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH) && !SDL_GetHint("SDL_MAC_MOUSE_FOCUS_CLICKTHROUGH"))
                installed_ = SDL_SetHintWithPriority(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1", SDL_HINT_DEFAULT);
        } else if (installed_) {
            if (SDL_GetHintBoolean(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, false))
                SDL_ResetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH);
            installed_ = false;
        }
    }
    ~WorkspaceClicks() { update(false); }
};

// A click need not be preceded by mouse motion. Collect the native edges
// for each pump before draining SDL, which can enqueue Up before the local
// AppKit monitor runs. Keep SDL's capture, button and pointer identities.
class ButtonLocation {
    struct Location {
        Id surface;
        Input type;
        unsigned button, modifiers;
        Point position;
    };
    std::deque<Location> pending_;

public:
    void remember(const Event& event) {
        pending_.push_back({event.surface, event.type, event.button, event.modifiers, event.position});
    }
    void reset() { pending_.clear(); }
    void apply(Event& edge) {
        for (auto it = pending_.begin(); it != pending_.end(); ++it) {
            const bool control_click = it->button == SDL_BUTTON_LEFT && (it->modifiers & Control) &&
                                       edge.button == SDL_BUTTON_RIGHT;
            if (it->surface == edge.surface && it->type == edge.type &&
                (it->button == edge.button || control_click)) {
                edge.position = it->position;
                pending_.erase(pending_.begin(), it + 1);
                return;
            }
        }
    }
};

// SDL wheel events carry its last mouse coordinates, even if an AppKit
// tablet has subsequently moved the system cursor. Keep one window-local
// pointer owner. A physical mouse move immediately wins ownership back.
class WheelAnchor {
    std::optional<std::pair<std::uint64_t, Point>> pen_;

public:
    void update(Event& e) {
        if (e.type == Input::WindowBlur || e.type == Input::WindowFocus)
            pen_.reset();
        if (e.device == Device::Pen || e.device == Device::Eraser) {
            if (e.type == Input::ProximityOut || e.type == Input::Cancel) {
                if (pen_ && pen_->first == e.pointer)
                    pen_.reset();
            } else if (e.type == Input::ProximityIn || e.type == Input::Move || e.type == Input::Down ||
                       e.type == Input::Up)
                pen_ = {{e.pointer, e.position}};
        } else if (e.device == Device::Mouse) {
            if (e.type == Input::Move || e.type == Input::Down || e.type == Input::Up)
                pen_.reset();
            if (e.type == Input::Wheel && pen_)
                e.position = pen_->second;
        }
    }
};
// Cocoa reports touch, coordinates, buttons and axes as separate SDL events
// for one NSEvent. Collect adjacent fields of one sample, never two edges.
class PenPackets {
    struct Batch {
        SDL_WindowID window{};
        Event primary{};
        bool edge{}, motion{}, axis{};
        std::vector<std::pair<unsigned, bool>> buttons;
    };
    std::optional<Batch> pending_;
    std::map<SDL_PenID, Event> last_;
    std::map<SDL_PenID, Device> contacts_;
    struct Delivery {
        std::uint64_t samples{}, batches{};
    };
    std::map<SDL_PenID, Delivery> deliveries_;
#ifdef _WIN32
    std::shared_ptr<void> observer_;
    TabletModel source_;
#endif

public:
#ifdef _WIN32
    void observe(SDL_Window* window) { observer_=observe_tablets(window); }
#endif
    // The mobile adapter emits this marker once per actual OS callback.
    // SDL suppresses unchanged coordinates and pressure. Carry their
    // counts to the next real event, without adding ink or a clock tick.
    template <class Emit> void delivery(SDL_PenID id, unsigned count, Emit emit) {
        flush(emit);
        if (!id || !count)
            return;
        auto& item = deliveries_[id];
        item.samples += count;
        ++item.batches;
    }
    void clear() {
        deliveries_.clear();
        last_.clear();
        contacts_.clear();
        pending_.reset();
    }
    template <class Emit> void flush(Emit emit) {
        if (!pending_)
            return;
        auto b = std::move(*pending_);
        pending_.reset();
        auto& e = b.primary;
        const auto id = SDL_PenID(e.pointer);
#ifdef _WIN32
        // SDL's Windows backend sends PEN_FLAG_ERASER as pen button 2
        // independently of PEN_FLAG_INVERTED. The barrel button stays free.
        if (e.buttons & SDL_PEN_INPUT_BUTTON_2) e.device=Device::Eraser;
        e.pen_vendor=source_.vendor;
        e.pen_product=source_.product;
#endif
#ifdef SPIDERUI_UIKIT
        e.pen_vendor=0x05ac;
#endif
        // A driver can drop its eraser bit before Up. Keep the same device
        // through the entire contact or Scene would reject the release.
        if (e.type==Input::Down) contacts_[id]=e.device;
        else if (auto it=contacts_.find(id);it!=contacts_.end()) {
            e.device=it->second;
            if (e.type==Input::Up) contacts_.erase(it);
        }
        last_[id] = e;
        if (b.edge || b.motion || b.axis) {
            if (auto it = deliveries_.find(id); it != deliveries_.end()) {
                e.pen_samples = std::exchange(it->second.samples, 0);
                e.pen_batches = std::exchange(it->second.batches, 0);
                if (e.type == Input::Up)
                    deliveries_.erase(it);
            }
            // SDL timestamps share the SDL_GetTicksNS clock. Measure after
            // coalescing axes without inventing a hardware sequence number.
            const auto now = SDL_GetTicksNS();
            e.input_age_ms = e.time_ns && now >= e.time_ns ? double(now - e.time_ns) / 1e6 : 0.;
            emit(e);
        }
        for (auto [button, down] : b.buttons) {
            e.type = Input::PenButton;
            e.button = button;
            e.pressed = down;
            emit(e);
        }
    }
    template <class Emit> bool feed(const SDL_Event& src, float scale, unsigned modifiers, Emit emit) {
#ifdef _WIN32
        TabletModel source;
        if (tablet_source(src,source)) {
            flush(emit);
            if (source!=source_) {
                last_.clear();
                source_=source;
            }
            return true;
        }
#endif
        SDL_PenID id{};
        SDL_WindowID win{};
        unsigned flags{};
        Point position{};
        const auto read = [&](const auto& e) {
            id = e.which;
            win = e.windowID;
            flags = e.pen_state;
            position = {e.x * scale, e.y * scale};
        };
        bool edge = false;
        switch (src.type) {
        case SDL_EVENT_PEN_MOTION:
            read(src.pmotion);
            break;
        case SDL_EVENT_PEN_DOWN:
        case SDL_EVENT_PEN_UP:
            read(src.ptouch);
            edge = true;
            break;
        case SDL_EVENT_PEN_AXIS:
            read(src.paxis);
            break;
        case SDL_EVENT_PEN_BUTTON_DOWN:
        case SDL_EVENT_PEN_BUTTON_UP:
            read(src.pbutton);
            break;
        case SDL_EVENT_PEN_PROXIMITY_OUT: {
            flush(emit);
            auto e = last_[src.pproximity.which];
            last_.erase(src.pproximity.which);
            contacts_.erase(src.pproximity.which);
            deliveries_.erase(src.pproximity.which);
            e.type = Input::ProximityOut;
            e.pointer = src.pproximity.which;
            e.time_ns = src.common.timestamp;
            if (e.device == Device::Mouse)
                e.device = Device::Pen;
            emit(e);
            return true;
        }
        default:
            flush(emit);
            return false;
        }
        if (pending_ && (pending_->window != win || pending_->primary.pointer != id ||
                         pending_->primary.time_ns != src.common.timestamp || (edge && pending_->edge) ||
                         (src.type == SDL_EVENT_PEN_MOTION && pending_->motion)))
            flush(emit);
        if (!pending_) {
            auto& b = pending_.emplace(Batch{});
            b.primary = last_[id];
            b.primary.pointer = id;
            b.window = win;
            b.primary.time_ns = src.common.timestamp;
            b.primary.type = Input::PenAxis;
            b.primary.device = (flags & SDL_PEN_INPUT_ERASER_TIP) ? Device::Eraser : Device::Pen;
            if ((flags & SDL_PEN_INPUT_DOWN) && last_[id].device == Device::Eraser)
                b.primary.device = Device::Eraser;
        }
        auto& b = *pending_;
        auto& e = b.primary;
        e.buttons = flags;
        e.modifiers = modifiers;
        if (!b.motion || src.type == SDL_EVENT_PEN_MOTION)
            e.position = position;
        if (edge) {
            b.edge = true;
            e.type = src.ptouch.down ? Input::Down : Input::Up;
            e.device = src.ptouch.eraser || (flags & SDL_PEN_INPUT_ERASER_TIP) ?
                       Device::Eraser : Device::Pen;
        } else if (src.type == SDL_EVENT_PEN_MOTION) {
            b.motion = true;
            if (!b.edge)
                e.type = Input::Move;
        } else if (src.type == SDL_EVENT_PEN_AXIS) {
            b.axis = true;
            switch (src.paxis.axis) {
            case SDL_PEN_AXIS_PRESSURE:
                e.pressure = src.paxis.value;
                break;
            case SDL_PEN_AXIS_XTILT:
                e.tilt_x = src.paxis.value;
                break;
            case SDL_PEN_AXIS_YTILT:
                e.tilt_y = src.paxis.value;
                break;
            case SDL_PEN_AXIS_ROTATION:
                e.rotation = src.paxis.value;
                e.pen_rotation = true;
                break;
            case SDL_PEN_AXIS_TANGENTIAL_PRESSURE:
                e.tangential = src.paxis.value;
                break;
            default:
                break;
            }
        } else
            b.buttons.emplace_back(src.pbutton.button, src.pbutton.down);
        return true;
    }
};
} // namespace spiderui::detail

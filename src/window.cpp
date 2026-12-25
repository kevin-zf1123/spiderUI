#include "placement.hpp"
#include "pen.hpp"
#include "panel_window.hpp"
#include "desktop_overlay.hpp"
#include "internal.hpp"
#include "window_controls.hpp"
#include <exception>
#ifdef SPIDERUI_UIKIT
#include <condition_variable>
#endif
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>

#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT)
#include "present_apple.hpp"
#endif
#ifdef SPIDERUI_COCOA
#include "input_apple.hpp"
#include <deque>
#include "menu_apple.hpp"
#endif
#ifdef SPIDERUI_UIKIT
#include "uikit.hpp"
#endif
namespace spiderui {
#ifdef SPIDERUI_COCOA
namespace detail {
bool tag_surface(SDL_Window*, std::span<const std::uint8_t>);
}
#endif
namespace {
struct WakeSignal {
    std::mutex guard;
#ifdef SPIDERUI_UIKIT
    std::condition_variable notified;
#endif
    Uint32 type{SDL_RegisterEvents(1)};
    bool queued{};
};
struct Inbox {
    std::mutex mutex;
    std::vector<std::function<void()>> ready;
    void drain() {
        std::vector<std::function<void()>> work;
        {
            std::lock_guard lock(mutex);
            work.swap(ready);
        }
        for (auto& task : work)
            task();
    }
};
struct Request {
    std::weak_ptr<Inbox> inbox;
    std::function<void(std::string)> deliver;
    std::string initial;
    PhotoSelection all{};
};
#ifndef SPIDERUI_UIKIT
void SDLCALL selection(void* opaque, const char* const* files, int) noexcept {
    std::unique_ptr<Request> pending(static_cast<Request*>(opaque));
    try {
        if (auto inbox = pending->inbox.lock()) {
            std::lock_guard lock(inbox->mutex);
            if (pending->all) {
                std::vector<PickedPhoto> result;
                for (auto path = files; path && *path; ++path)
                    result.push_back({*path, {}});
                inbox->ready.emplace_back(
                    [fn = std::move(pending->all), result = std::move(result)]() mutable { fn(std::move(result)); });
                return;
            }
            inbox->ready.emplace_back(
                [fn = std::move(pending->deliver), value = std::string(files && files[0] ? files[0] : "")] {
                    if (fn)
                        fn(value);
                });
        }
    } catch (...) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Unable to enqueue file selection");
    }
}
#endif
unsigned modifiers(SDL_Keymod m) {
    return ((m & SDL_KMOD_SHIFT) ? unsigned(Shift) : 0u) | ((m & SDL_KMOD_CTRL) ? unsigned(Control) : 0u) |
           ((m & SDL_KMOD_ALT) ? unsigned(Alt) : 0u) | ((m & SDL_KMOD_GUI) ? unsigned(Command) : 0u);
}
Key key(SDL_Keycode k) {
    if (k >= SDLK_F1 && k <= SDLK_F12)
        return Key(int(Key::F1) + int(k - SDLK_F1));
    if (k >= SDLK_KP_1 && k <= SDLK_KP_9)
        return Key('1' + int(k - SDLK_KP_1));
    switch (k) {
    case SDLK_KP_0:
        return Key('0');
    case SDLK_KP_PERIOD:
    case SDLK_KP_DECIMAL:
        return Key('.');
    case SDLK_KP_COMMA:
        return Key(',');
    case SDLK_KP_PLUS:
        return Key('+');
    case SDLK_KP_MINUS:
        return Key('-');
    case SDLK_LGUI:
    case SDLK_RGUI:
        return Key::Command;
    case SDLK_LCTRL:
    case SDLK_RCTRL:
        return Key::Control;
    case SDLK_LALT:
    case SDLK_RALT:
        return Key::Alt;
    case SDLK_LSHIFT:
    case SDLK_RSHIFT:
        return Key::Shift;
    case SDLK_ESCAPE:
        return Key::Escape;
    case SDLK_UP:
        return Key::Up;
    case SDLK_DOWN:
        return Key::Down;
    case SDLK_LEFT:
        return Key::Left;
    case SDLK_RIGHT:
        return Key::Right;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        return Key::Return;
    case SDLK_BACKSPACE:
        return Key::Backspace;
    case SDLK_DELETE:
        return Key::Delete;
    case SDLK_HOME:
        return Key::Home;
    case SDLK_END:
        return Key::End;
    case SDLK_PAGEUP:
        return Key::PageUp;
    case SDLK_PAGEDOWN:
        return Key::PageDown;
    case SDLK_TAB:
        return Key::Tab;
    default:
        if (k >= 'a' && k <= 'z')
            return Key(k - 32);
        return k >= 32 && k < 127 ? Key(k) : Key::None;
    }
}
class Host final : public Window {
    detail::Video video_;
    std::unique_ptr<detail::Renderer> renderer_;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> native_;
    bool exchange_{};
    Backend backend_{};
    bool hidden_{};
    std::optional<detail::WindowControls> controls_;
    const Callbacks* pumping_{};
    std::exception_ptr live_error_;
    static SDL_HitTestResult SDLCALL hit_test(SDL_Window*, const SDL_Point* at, void* context) noexcept {
        auto& host = *static_cast<Host*>(context);
        if (!host.controls_ || host.fullscreen() || host.scene_.captured() || host.controls_->held() ||
            host.scene_.popup() || host.scene_.modal())
            return SDL_HITTEST_NORMAL;
        const float scale = host.coordinate_scale_;
        const Point point{at->x * scale, at->y * scale};
        const auto view = host.scene_.viewport();
        // Cocoa and X11 consume button packets in a native drag zone. Use
        // client coordinates here so the same handle can detect a double tap.
        if (!host.compositor_move_ && host.controls_->grip(view).contains(point))
            return SDL_HITTEST_NORMAL;
        return host.controls_->edge(view, point, host.maximized());
    }
    static bool SDLCALL resize_tick(void* context, SDL_Event* event) noexcept {
        if (event->type != SDL_EVENT_WINDOW_EXPOSED || event->window.data1 != 1 || !SDL_IsMainThread())
            return true;
        auto& host = *static_cast<Host*>(context);
        if (host.pumping_ && !host.live_error_ && event->window.windowID == SDL_GetWindowID(host.win())) {
            auto* cb = std::exchange(host.pumping_, nullptr);
            try {
                host.live_frame(*cb);
            } catch (...) {
                // Never propagate exceptions through SDL or the OS window procedure.
                host.live_error_ = std::current_exception();
            }
            host.pumping_ = cb;
        }
        return true;
    }
    bool compositor_move_{};
    struct WindowDrag {
        Point grab;
        bool moved{};
    };
    std::optional<WindowDrag> window_drag_;
    void toggle_maximized() {
        if (fullscreen())
            SDL_SetWindowFullscreen(win(), false);
        if (maximized())
            SDL_RestoreWindow(win());
        else
            SDL_MaximizeWindow(win());
    }
    bool window_input(const Event& e) {
        if (!controls_)
            return false;
        const auto view = scene_.viewport();
        const bool was_gripping = controls_->gripping();
        auto r = controls_->input(view, e, scene_.captured() || scene_.popup() || scene_.modal(), fullscreen());
        if (controls_->gripping() && !was_gripping) {
            window_drag_ = WindowDrag{e.position};
            SDL_CaptureMouse(true);
        } else if (window_drag_ && !controls_->gripping()) {
            window_drag_.reset();
            SDL_CaptureMouse(false);
            placement_changed_ = true;
        } else if (window_drag_ && r.consumed && e.type == Input::Move && !compositor_move_) {
            auto& drag = *window_drag_;
            if (std::hypot(e.position.x - drag.grab.x, e.position.y - drag.grab.y) > drag_threshold(e.device))
                drag.moved = true;
            if (drag.moved) {
                float x{}, y{};
                SDL_GetGlobalMouseState(&x, &y);
                if (maximized())
                    SDL_RestoreWindow(win());
                SDL_SetWindowPosition(win(), int(std::round(x - drag.grab.x / coordinate_scale_)),
                                      int(std::round(y - drag.grab.y / coordinate_scale_)));
            }
        }
        if (r.changed)
            scene_.invalidate_surface(0, controls_->bounds(view).inset(-24));
        using Part = detail::WindowControls::Part;
        switch (r.activate) {
        case Part::Close: {
            // Use the ordinary save/close negotiation, including modals.
            SDL_Event event{};
            event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
            event.window.windowID = SDL_GetWindowID(win());
            SDL_PushEvent(&event);
            break;
        }
        case Part::Minimize:
            SDL_MinimizeWindow(win());
            break;
        case Part::Fullscreen:
            SDL_SetWindowFullscreen(win(), !fullscreen());
            break;
        case Part::Zoom:
            toggle_maximized();
            break;
        default:
            break;
        }
        return r.consumed;
    }
    std::map<Id,std::unique_ptr<detail::PanelSurface>> panels_;
    detail::DesktopOverlay panel_overlay_;
    SDL_Window* text_window_{};
    Id surface_id(SDL_Window* window) const {
        if (!window || window==win())return 0;
        for (const auto& [id,panel]:panels_)
            if (panel->window()==window)return id;
        return 0;
    }
    std::shared_ptr<Inbox> inbox_ = std::make_shared<Inbox>();
    Scene scene_;
#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT)
    std::unique_ptr<detail::MetalPresenter> presenter_;
    std::optional<Frame> staged_;
    std::chrono::steady_clock::time_point ink_until_{};
    std::function<void(Picture)> scheduled_readback_;
    double drawable_wait_{};
#endif
#ifdef SPIDERUI_COCOA
    std::shared_ptr<detail::AppleInput> apple_input_;
    std::function<void()> pencil_tap_;
    detail::ButtonLocation button_location_;
    detail::WorkspaceClicks workspace_clicks_;
    void update_workspace_clicks() {
        auto* focused = SDL_GetKeyboardFocus();
        workspace_clicks_.update(!panels_.empty() && (focused == win() || surface_id(focused) != 0));
    }
    std::deque<Event> native_packets_;
    Uint32 packet_event_{};
    bool post_packet(Event e) {
        auto panel = panels_.find(e.surface);
        if (e.surface && panel==panels_.end())
            return false;
        const auto factor=e.surface ? panel->second->factor() : coordinate_scale_;
        e.position.x *= factor;
        e.position.y *= factor;
        if (e.device == Device::Mouse && (e.type == Input::Down || e.type == Input::Up)) {
            button_location_.remember(e);
            return false;
        }
        if (e.device == Device::Trackpad) {
            if (scene_.captured() || scene_.popup())
                return false;
            // A modal can own a zoomable canvas. Hit testing on its surface
            // stops at the modal, so no gesture reaches a covered canvas.
            if (auto modal = scene_.modal(); modal && scene_.surface_of(modal) != e.surface)
                return false;
            auto target = scene_.hit(e.position,e.surface);
            if (!target || !scene_.get(target).accepts_trackpad)
                return false;
            if (e.type == Input::Pan) {
                e.wheel.x *= factor;
                e.wheel.y *= factor;
            }
        }
        SDL_Event next{};
        next.type = packet_event_;
        next.user.windowID = SDL_GetWindowID(win());
        native_packets_.push_back(std::move(e));
        if (SDL_PushEvent(&next))
            return true;
        native_packets_.pop_back();
        return false;
    }
    std::shared_ptr<detail::WindowTitle> title_;
    std::shared_ptr<detail::MenuBar> menus_;
#endif
    std::vector<std::uint8_t> output_profile_;
    std::map<Id, std::vector<DroppedFile>> drops_;
    detail::WheelAnchor wheel_;
#ifdef __ANDROID__
    detail::StylusButtons stylus_buttons_;
    std::function<void(bool)> stylus_gesture_;
#endif
    void dispatch(Event e) {
#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT)
        if (interactive_ && !e.surface && (e.device == Device::Pen || e.device == Device::Eraser) &&
            (e.type == Input::Down || e.type == Input::Up || (e.type == Input::Move && scene_.captured())))
            ink_until_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(40);
#endif
#ifdef __ANDROID__
        if (auto gesture = stylus_buttons_.gesture(e); gesture && stylus_gesture_)
            stylus_gesture_(*gesture);
#endif
        if (e.surface) {
            auto it=panels_.find(e.surface);
            if(it==panels_.end())return;
            it->second->wheel.update(e);
        } else wheel_.update(e);
        if (!window_input(e)) scene_.dispatch(e);
    }
    detail::PenPackets pens_;
#if defined(SPIDERUI_UIKIT) || defined(__ANDROID__)
    Uint32 pen_batch_event_{};
#endif
#ifdef SPIDERUI_UIKIT
    bool suppress_hud_{};
    std::shared_ptr<detail::UIKitHost> uikit_;
#endif
#ifndef SPIDERUI_UIKIT
    using NativePointer = std::unique_ptr<SDL_Cursor, decltype(&SDL_DestroyCursor)>;
    NativePointer pointer_{nullptr, SDL_DestroyCursor};
    Picture pointer_source_, pointer_large_;
    int hotspot_x_{}, hotspot_y_{};
    bool hidden_pointer_{};
#endif
    std::optional<Theme> native_theme_;
    void sync_window_theme() {
        if (native_theme_ == scene_.theme()) return;
        detail::theme_window(win(), scene_.theme());
        native_theme_ = scene_.theme();
    }
    bool interactive_{}, wait_tick_{};
    bool mouse_owned_{};
    bool vsync_{true}, closed_{}, text_active_{}, relayout_{true};
    WindowPlacement* placement_{};
    bool placement_changed_{};
    float scale_{1}, coordinate_scale_{1};
    std::function<void()> shutdown_;
    std::function<void(Picture)> capture_;
    std::optional<Frame> pending_frame_;
    const std::shared_ptr<WakeSignal> signal_ = std::make_shared<WakeSignal>();
    bool ready() const {
#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT)
        if (presenter_)
            return presenter_->ready();
#endif
        return renderer_->ready();
    }
    SDL_Window* win() const { return native_.get(); }
    Request* request(std::function<void(std::string)> fn, std::string_view initial = {}) {
        return new Request{inbox_, std::move(fn), std::string(initial)};
    }
    void layout(const Callbacks& cb) {
        int w{}, h{};
        if (!SDL_GetWindowSizeInPixels(win(), &w, &h))
            detail::fail("Get display size");
        if (w <= 0 || h <= 0)
            return;
        scale_ = SDL_GetWindowDisplayScale(win());
        if (!(scale_ > 0))
            scale_ = 1;
        coordinate_scale_ = SDL_GetWindowPixelDensity(win()) / scale_;
#ifdef SPIDERUI_UIKIT
        if(suppress_hud_)detail::disable_metal_hud(win());
#endif
        scene_.resize(float(w) / scale_, float(h) / scale_);
        if (cb.layout)
            cb.layout(*this);
        scene_.invalidate();
        relayout_ = false;
    }
    void handle(const SDL_Event& e, const Callbacks& cb) {
        if (e.type == signal_->type) {
            std::lock_guard lock(signal_->guard);
            signal_->queued = false;
            return;
        }
        auto* source=SDL_GetWindowFromEvent(&e);
        const auto sid=surface_id(source);
        if (source && source!=win() && !sid) return;
        if (!source && e.type>=SDL_EVENT_WINDOW_FIRST && e.type<=SDL_EVENT_WINDOW_LAST && e.window.windowID)
            return;
        auto* child=sid?panels_.at(sid).get():nullptr;
#ifdef SPIDERUI_COCOA
        // SDL reinstates the original windowed style after a full-screen Space.
        if (controls_ && source == win() && e.type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN)
            detail::use_client_frame(win());
#endif
        if ((placement_ || controls_) && source == win()) {
            switch(e.type) {
            case SDL_EVENT_WINDOW_MOVED:
            case SDL_EVENT_WINDOW_RESIZED:
            case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
            case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
            case SDL_EVENT_WINDOW_MAXIMIZED:
            case SDL_EVENT_WINDOW_RESTORED:
            case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
                placement_changed_=true;
                break;
            default:break;
            }
        }
        const float units=child?child->factor():coordinate_scale_;
        Event ev{};
        ev.surface=sid;
        ev.time_ns = e.common.timestamp;
        ev.modifiers = modifiers(SDL_GetModState());
        const auto point = [&](float x, float y) { return Point{x * units, y * units}; };
        auto& packets=child?child->pens:pens_;
#ifdef SPIDERUI_COCOA
        // The native monitor delivers complete contacts through packet_event_.
        // AppKit can also forward the activating press to SDL, without the lift
        // that the monitor consumes. Never capture that second pointer.
        if (e.type >= SDL_EVENT_PEN_PROXIMITY_IN && e.type <= SDL_EVENT_PEN_AXIS &&
            (child ? bool(child->input) : bool(apple_input_)))
            return;
#endif
#if defined(SPIDERUI_UIKIT) || defined(__ANDROID__)
        if (pen_batch_event_ && e.type == pen_batch_event_) {
            if (e.user.code > 0)
                packets.delivery(SDL_PenID(reinterpret_cast<std::uintptr_t>(e.user.data1)), unsigned(e.user.code),
                                 [&](Event packet) {
                                     packet.surface = sid;
                                     dispatch(packet);
                                 });
            return;
        }
#endif
        if (packets.feed(e, units, ev.modifiers, [&](Event packet) { packet.surface=sid; dispatch(packet); }))
            return;
#ifdef SPIDERUI_COCOA
        if (packet_event_ && e.type == packet_event_) {
            if (!native_packets_.empty()) {
                auto packet = std::move(native_packets_.front());
                native_packets_.pop_front();
                apple_input_->delivered(packet);
                dispatch(std::move(packet));
                update_text();
            }
            return;
        }
#endif
#if defined(SPIDERUI_UIKIT) || defined(__ANDROID__)
        // A system picker or task switch can end a contact without a terminal
        // pointer event. Release it before saving or recycling the surface.
        if (e.type == SDL_EVENT_WINDOW_MINIMIZED || e.type == SDL_EVENT_WILL_ENTER_BACKGROUND) {
            packets.clear();
            scene_.cancel_capture();
#ifdef __ANDROID__
            stylus_buttons_ = {};
#endif
        }
#endif
        switch (e.type) {
#ifdef __ANDROID__
        // SDL sends mobile app events only to watches. The matching window
        // events are queued and handled here on the rendering thread.
        case SDL_EVENT_WINDOW_RESTORED:
            // Android replaces the Surface when a system picker covers the
            // Activity. Reclaim it even when the client size has not changed.
            if (exchange_) {
                SDL_ReleaseWindowFromGPUDevice(renderer_->device(), win());
                exchange_ = SDL_ClaimWindowForGPUDevice(renderer_->device(), win());
                if (!exchange_)
                    detail::fail("Restore Android window swapchain");
                if (!vsync_) {
                    vsync_ = true;
                    set_vsync(false);
                }
            }
            relayout_ = true;
            return;
        case SDL_EVENT_WINDOW_MINIMIZED:
            if (cb.background)
                cb.background(*this);
            return;
#endif
#ifdef SPIDERUI_UIKIT
        case SDL_EVENT_DID_ENTER_FOREGROUND:
            if (suppress_hud_)detail::disable_metal_hud(win());
            return;
#endif
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
            if (cb.background)
                cb.background(*this);
            return;
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (child) {
                if (cb.panel_closed) cb.panel_closed(*this,sid);
                return;
            }
            if (!cb.close_requested || cb.close_requested(*this))
                close();
            return;
        case SDL_EVENT_WINDOW_HIT_TEST:
            // The Wayland adapter reports the press before handing the
            // button sequence to the compositor. No mouse down follows it.
            if (source == win() && compositor_move_ && controls_ && !fullscreen() && !scene_.captured() &&
                !scene_.modal() && !scene_.popup() &&
                controls_->compositor_press(scene_.viewport(), point(float(e.window.data1), float(e.window.data2)),
                                             e.common.timestamp))
                toggle_maximized();
            return;
        case SDL_EVENT_SYSTEM_THEME_CHANGED:
            native_theme_.reset();
            return;
        case SDL_EVENT_DISPLAY_ADDED:
        case SDL_EVENT_DISPLAY_REMOVED:
        case SDL_EVENT_DISPLAY_MOVED:
        case SDL_EVENT_DISPLAY_USABLE_BOUNDS_CHANGED:
        case SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED:
        case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
        case SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED:
            placement_changed_ = true;
#ifdef SPIDERUI_COCOA
            if (apple_input_) apple_input_->refresh_display();
#endif
            relayout_=true;
            return;
        case SDL_EVENT_WINDOW_MOVED:
            if(!child && !panels_.empty())relayout_=true;
            return;
        case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        case SDL_EVENT_WINDOW_ICCPROF_CHANGED:
            if (child) {
                child->monitor_changed = true;
                scene_.invalidate_surface(sid);
                relayout_=true;
                return;
            }
#ifdef SPIDERUI_COCOA
            if (apple_input_) apple_input_->refresh_display();
#endif
            if (cb.display_changed)
                cb.display_changed(*this);
            scene_.invalidate();
            return;
        case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
            if (child) {
                scene_.invalidate_surface(sid);
                if (e.type==SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) relayout_=true;
                return;
            }
            relayout_ = true;
            return;
        case SDL_EVENT_WINDOW_EXPOSED:
            scene_.invalidate_surface(sid);
            return;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            pointer_image({}, {}, 0, 0);
            pointer_visible(true);
#ifdef SPIDERUI_COCOA
            update_workspace_clicks();
            if (child && child->input)
                child->input->reset();
            else if (apple_input_)
                apple_input_->reset();
#endif
            ev.type = Input::WindowBlur;
            packets.clear();
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
#ifdef SPIDERUI_COCOA
            update_workspace_clicks();
#endif
            ev.type = Input::WindowFocus;
            break;
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            if (scene_.captured())
                return;
            ev.type = Input::Move;
            ev.position = {-1, -1};
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
#ifdef SPIDERUI_UIKIT
            if (text_active_ && e.key.key != SDLK_ESCAPE && e.key.key != SDLK_TAB)
                return;
#endif
            ev.type = e.key.down ? Input::KeyDown : Input::KeyUp;
            ev.device = Device::Keyboard;
            ev.key = key(e.key.key);
            ev.modifiers = modifiers(e.key.mod);
            ev.repeat = e.key.repeat;
            if (!scene_.popup() && !text_active_ && !scene_.modal() && cb.key && cb.key(*this, ev))
                return;
            break;
        case SDL_EVENT_TEXT_INPUT:
        case SDL_EVENT_TEXT_EDITING:
#ifdef SPIDERUI_UIKIT
            if (text_active_)
                return;
#endif
            ev.type = e.type == SDL_EVENT_TEXT_INPUT ? Input::Text : Input::Composition;
            ev.device = Device::Keyboard;
            ev.text = e.type == SDL_EVENT_TEXT_INPUT ? e.text.text : e.edit.text;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.which == SDL_PEN_MOUSEID || e.button.which == SDL_TOUCH_MOUSEID)
                return;
            ev.pointer = e.button.which;
            ev.button = e.button.button;
            ev.clicks = e.button.clicks;
            ev.pressed = e.button.down;
            ev.buttons = SDL_BUTTON_MASK(e.button.button);
            ev.type = e.button.down ? Input::Down : Input::Up;
            ev.position = point(e.button.x, e.button.y);
#ifdef SPIDERUI_COCOA
            button_location_.apply(ev);
#endif
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (e.motion.which == SDL_PEN_MOUSEID || e.motion.which == SDL_TOUCH_MOUSEID)
                return;
            ev.pointer = e.motion.which;
            ev.buttons = e.motion.state;
            ev.type = Input::Move;
            ev.position = point(e.motion.x, e.motion.y);
            break;
        case SDL_EVENT_MOUSE_WHEEL: {
#ifdef SPIDERUI_COCOA
            // Cocoa supplies user-oriented deltas for trackpad scrolls
            // forwarded to SDL as well as ordinary mouse wheels.
            constexpr float sign = 1.f;
#else
            const float sign = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.f : 1.f;
#endif
            ev.pointer = e.wheel.which;
            ev.type = Input::Wheel;
            ev.wheel = {sign * e.wheel.x, sign * e.wheel.y};
            ev.position = point(e.wheel.mouse_x, e.wheel.mouse_y);
            break;
        }
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_CANCELED:
#ifdef SPIDERUI_COCOA
            if (SDL_GetTouchDeviceType(e.tfinger.touchID) != SDL_TOUCH_DEVICE_DIRECT)
                return;
#endif
            if (e.tfinger.touchID == SDL_MOUSE_TOUCHID || e.tfinger.touchID == SDL_PEN_TOUCHID)
                return;
            ev.device = Device::Touch;
#ifdef __ANDROID__
            // MotionEvent pointer IDs are local to each input device.
            ev.pointer = (std::uint64_t(Uint32(e.tfinger.touchID)) << 32) | Uint32(e.tfinger.fingerID);
#else
            ev.pointer = e.tfinger.fingerID;
#endif
            ev.pressure = e.tfinger.pressure;
            ev.type = e.type == SDL_EVENT_FINGER_UP         ? Input::Up
                      : e.type == SDL_EVENT_FINGER_DOWN     ? Input::Down
                      : e.type == SDL_EVENT_FINGER_CANCELED ? Input::Cancel
                                                            : Input::Move;
            ev.position = {e.tfinger.x * scene_.viewport(sid).w, e.tfinger.y * scene_.viewport(sid).h};
            break;
        case SDL_EVENT_DROP_BEGIN:
            if (cb.drop_at)
                drops_[sid].clear();
            return;
        case SDL_EVENT_DROP_POSITION:
            if (cb.drop_at)
                cb.drop_at(*this, {{}, point(e.drop.x, e.drop.y), sid, {}, DroppedFile::Phase::Hover});
            return;
        case SDL_EVENT_DROP_FILE:
            if (e.drop.data && cb.drop_at) {
                DroppedFile item{e.drop.data, point(e.drop.x, e.drop.y), sid, {}};
                if (auto group = drops_.find(sid); group != drops_.end())
                    group->second.push_back(std::move(item));
                else
                    cb.drop_at(*this, std::move(item));
            } else if (cb.drop && e.drop.data)
                cb.drop(*this, e.drop.data);
            return;
        case SDL_EVENT_DROP_COMPLETE:
            if (cb.drop_at) {
                if (auto batch = drops_.extract(sid); !batch.empty()) {
                    auto& items = batch.mapped();
                    for (std::size_t i = 0; i < items.size(); ++i) {
                        items[i].index = i;
                        items[i].count = items.size();
                        cb.drop_at(*this, std::move(items[i]));
                    }
                }
                cb.drop_at(*this, {{}, point(e.drop.x, e.drop.y), sid, {}, DroppedFile::Phase::Leave});
            }
            return;
        default:
            return;
        }
        dispatch(ev);
        update_text();
        if (cb.focus_changed && (ev.type == Input::WindowFocus || ev.type == Input::WindowBlur))
            cb.focus_changed(*this, ev.type == Input::WindowFocus);
    }
    void update_text() {
        if (mouse_owned_ != scene_.mouse_captured()) {
            mouse_owned_ = scene_.mouse_captured();
            SDL_CaptureMouse(mouse_owned_);
        }
        const auto id = scene_.focused();
        const auto sid=scene_.surface_of(id);
        auto* next=id && scene_.get(id).kind == Kind::TextField ? (sid?panels_.at(sid)->window():win()) : nullptr;
#ifdef SPIDERUI_UIKIT
        if (uikit_) {
            text_active_ = uikit_->edit(scene_);
            return;
        }
#endif
        if (next!=text_window_) {
            if(text_window_) SDL_StopTextInput(text_window_);
            if(next) SDL_StartTextInput(next);
            text_window_=next;
            text_active_=bool(next);
        }
        if (next) {
            auto b = scene_.bounds(id);
            const float factor=sid?panels_.at(sid)->factor():coordinate_scale_;
            const SDL_Rect r{int(b.x/factor),int(b.y/factor),std::max(1,int(b.w/factor)),std::max(1,int(b.h/factor))};
            SDL_SetTextInputArea(next,&r,0);
        }
    }

public:
    explicit Host(const WindowOptions& options,WindowPlacement* placement=nullptr)
        : native_(detail::create_main_window(options,placement),SDL_DestroyWindow),
          placement_(options.hidden?nullptr:placement) {
        if (!win())
            detail::fail("Create native window");
        backend_=options.backend;
        hidden_=options.hidden;
#if defined(SPIDERUI_UIKIT) || defined(__ANDROID__)
        // Stock SDL continues to work and leaves the native rate unknown.
        const auto kind = SDL_RegisterEvents(1);
        if (kind >= SDL_EVENT_USER && kind < SDL_EVENT_LAST &&
            SDL_SetNumberProperty(SDL_GetWindowProperties(win()), "spiderui.pen.batch", kind))
            pen_batch_event_ = kind;
#endif
#if !defined(SPIDERUI_UIKIT) && !defined(__ANDROID__)
        if (options.client_frame) {
            const auto* driver = SDL_GetCurrentVideoDriver();
            compositor_move_ = driver && std::string_view(driver) == "wayland";
#ifdef SPIDERUI_COCOA
            controls_.emplace(detail::WindowControls::Layout::Mac);
#elif defined(_WIN32)
            controls_.emplace(detail::WindowControls::Layout::Windows);
#else
            controls_.emplace(detail::WindowControls::Layout::Right);
#endif
            if (!SDL_SetWindowHitTest(win(), hit_test, this)) {
                // Keep window movement and resizing available on compositors
                // without client hit testing.
                SDL_SetWindowBordered(win(), true);
                controls_.reset();
            }
        }
#endif
#ifdef _WIN32
        pens_.observe(win());
        // The initial client area may be taller than a small desktop. Keep
        // the title bar and bottom controls inside the chosen work area.
        if (!hidden_) {
            SDL_Rect work{};
            int t{}, l{}, b{}, r{}, width{}, height{};
            if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(win()), &work) &&
                SDL_GetWindowBordersSize(win(), &t, &l, &b, &r) &&
                SDL_GetWindowSize(win(), &width, &height)) {
                const int available_w = work.w - l - r, available_h = work.h - t - b;
                if (available_w > 0 && available_h > 0 && (width > available_w || height > available_h)) {
                    const auto w = std::min(available_w, width), h = std::min(available_h, height);
                    if (SDL_SetWindowSize(win(), w, h))
                        SDL_SetWindowPosition(win(), work.x + l + (available_w - w) / 2,
                                              work.y + t + (available_h - h) / 2);
                }
            }
        }
#endif
        interactive_ = options.low_latency && !options.hidden;
#ifdef SPIDERUI_COCOA
        if (controls_)
            detail::use_client_frame(win());
        else if (options.center_title)
            title_ = detail::center_title(win());
        if(placement_ && placement_->valid() && placement_->maximized)
            detail::maximize_if_needed(win());
#endif
#ifdef SPIDERUI_UIKIT
        suppress_hud_ = options.suppress_metal_hud;
#endif
#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT)
        if (options.low_latency && options.backend != Backend::Vulkan) {
            presenter_ = detail::make_presenter(win(), options.hidden, waker());
#ifdef SPIDERUI_UIKIT
            if (suppress_hud_)
                detail::disable_metal_hud(win());
            vsync_ = true;
#else
            presenter_->sync(options.vsync);
            vsync_ = options.vsync;
#endif
            return;
        }
#endif
        renderer_ = std::make_unique<detail::Renderer>(options.backend);
        exchange_=SDL_ClaimWindowForGPUDevice(renderer_->device(),win());
        if(!exchange_) {
#if defined(__linux__) || defined(__FreeBSD__)
            // A Vulkan device may compute and render correctly while the
            // Wayland compositor can't import that device's swapchain.
            // Keep the GPU path and copy only its final image to the window.
            const auto* driver=SDL_GetCurrentVideoDriver();
            const bool offscreen = hidden_ && driver && std::string_view(driver) == "offscreen";
            if (!offscreen && (!driver || std::string_view(driver) != "wayland"))
                detail::fail("Create window swapchain");
            SDL_ClearError();
            if(!hidden_&&!SDL_GetWindowSurface(win()))
                detail::fail("Create compositor surface");
#else
            detail::fail("Create window swapchain");
#endif
        }
#ifdef SPIDERUI_UIKIT
        suppress_hud_=options.suppress_metal_hud;
        if(suppress_hud_)detail::disable_metal_hud(win());
#endif
        if (options.low_latency) {
            SDL_SetGPUAllowedFramesInFlight(renderer_->device(), 1);
            renderer_->pace_frames();
        }
        if (!options.vsync)
            set_vsync(false);
    }
    Desktop desktop() const override {
        Desktop result;
#ifndef SPIDERUI_UIKIT
        if (hidden_) return result;
        const auto* driver=SDL_GetCurrentVideoDriver();
        if (driver && std::string_view(driver)=="wayland"){
            result.compositor_positions=true;
            return result;
        }
        int x{},y{},n{};
        if (!SDL_GetWindowPosition(win(),&x,&y)) return result;
        result.origin={x*coordinate_scale_,y*coordinate_scale_};
        std::unique_ptr<SDL_DisplayID,decltype(&SDL_free)> displays(SDL_GetDisplays(&n),SDL_free);
        for(int i=0;displays && i<n;++i) {
            SDL_Rect b{};
            if(SDL_GetDisplayUsableBounds(displays.get()[i],&b) && b.w>0 && b.h>0)
                result.work_areas.push_back({b.x*coordinate_scale_,b.y*coordinate_scale_,
                                             b.w*coordinate_scale_,b.h*coordinate_scale_});
        }
#endif
        return result;
    }
    void panel_windows(std::span<const PanelWindow> windows) override {
        for(auto it=panels_.begin();it!=panels_.end();) {
            if (std::ranges::find(windows,it->first,&PanelWindow::id)!=windows.end()) {++it;continue;}
            if (it->second->window()==text_window_) {
                SDL_StopTextInput(text_window_);
                text_window_=nullptr;
                text_active_=false;
            }
            scene_.release_surface(it->first);
            it=panels_.erase(it);
        }
        for(const auto& spec:windows) {
            const auto b=spec.bounds;
            if (!spec.id || b.empty() || !std::isfinite(b.x+b.y+b.w+b.h))
                throw std::invalid_argument("Invalid panel window");
            auto it=panels_.find(spec.id);
            if(it==panels_.end()) {
                auto panel=std::make_unique<detail::PanelSurface>(win(),backend_,spec,coordinate_scale_,vsync_,waker());
#ifdef SPIDERUI_COCOA
                if (apple_input_) {
                    panel->input = detail::attach_input(
                        panel->window(),
                        [this, id = spec.id](Event e) {
                            e.surface = id;
                            return post_packet(std::move(e));
                        },
                        pencil_tap_);
                }
#endif
                panels_.emplace(spec.id,std::move(panel));
            } else it->second->update(spec,coordinate_scale_);
            scene_.resize(b.w,b.h,spec.id);
        }
#ifdef SPIDERUI_COCOA
        update_workspace_clicks();
#endif
    }
    float panel_scale(Id id) const override {
        const auto panel=panels_.find(id);
        if(panel==panels_.end())return 1.f;
        const float unit=panel->second->factor();
        return unit>0 ? coordinate_scale_/unit : 1.f;
    }
    void panel_hint(Rect b) override {
#ifdef SPIDERUI_COCOA
        detail::panel_hint(win(),b);
#else
        panel_overlay_.show(win(),b,coordinate_scale_);
#endif
    }
    void raise_panel(Id id) override {
        if(auto it=panels_.find(id);it!=panels_.end())
            SDL_RaiseWindow(it->second->window());
    }
    std::function<void()> waker() override {
        return [weak = std::weak_ptr(signal_)] {
            if (auto signal = weak.lock()) {
                std::lock_guard lock(signal->guard);
                if (signal->type && !signal->queued) {
                    SDL_Event e{};
                    e.type = signal->type;
                    signal->queued = SDL_PushEvent(&e);
#ifdef SPIDERUI_UIKIT
                    signal->notified.notify_one();
#endif
                }
            }
        };
    }
    void on_shutdown(std::function<void()> fn) override { shutdown_=std::move(fn); }
    ~Host() override {
        if (controls_) SDL_SetWindowHitTest(win(), nullptr, nullptr);
        if(shutdown_){
            try { shutdown_(); }
            catch(...) { SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,"Window shutdown handler failed"); }
        }
        panel_hint({});
        panels_.clear();
        pointer_image({}, {}, 0, 0);
        {
            std::lock_guard lock(signal_->guard);
            signal_->type = 0;
        }
        pointer_visible(true);
#ifdef SPIDERUI_COCOA
        menus_.reset();
        title_.reset();
        apple_input_.reset();
#endif
#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT)
        presenter_.reset();
#endif
        inbox_.reset();
        if (renderer_&&exchange_)
            SDL_ReleaseWindowFromGPUDevice(renderer_->device(), win());
    }
    Scene& scene() override { return scene_; }
    float scale() const override { return scale_; }
    bool vsync() const override { return vsync_; }
    std::string_view driver() const override { return renderer_ ? renderer_->driver() : "metal"; }
    bool fullscreen() const override { return (SDL_GetWindowFlags(win()) & SDL_WINDOW_FULLSCREEN) != 0; }
    bool maximized() const override { return (SDL_GetWindowFlags(win()) & SDL_WINDOW_MAXIMIZED) != 0; }
#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT)
    double drawable_wait_ms() const override { return drawable_wait_; }
#endif
    float surface_scale(Id id) const override {
        if (auto it = panels_.find(id); it != panels_.end()) {
            auto s = SDL_GetWindowDisplayScale(it->second->window());
            if (s > 0) return s;
        }
        return scale();
    }
    std::vector<std::uint8_t> display_profile() const override { return surface_profile(0); }
    std::vector<std::uint8_t> surface_profile(Id id) const override {
#ifdef SPIDERUI_COCOA
        auto* native = win();
        if (id) {
            auto it = panels_.find(id);
            if (it == panels_.end()) return {};
            native = it->second->window();
        }
        std::size_t n = 0;
        std::unique_ptr<std::uint8_t, decltype(&SDL_free)> data(
            static_cast<std::uint8_t*>(SDL_GetWindowICCProfile(native, &n)), SDL_free);
        if (data && n)
            return {data.get(), data.get() + n};
#else
        (void)id;
#endif
        return {};
    }
    bool set_surface_profile(Id id, std::span<const std::uint8_t> profile) override {
        if (!id) return set_output_profile(profile);
        auto it = panels_.find(id);
        if (it == panels_.end()) return false;
#ifdef SPIDERUI_COCOA
        return detail::tag_surface(it->second->window(), profile);
#else
        return profile.empty();
#endif
    }
    bool set_output_profile(std::span<const std::uint8_t> profile) override {
#ifdef SPIDERUI_COCOA
        std::vector<std::uint8_t> next(profile.begin(), profile.end());
        if (!detail::tag_surface(win(), profile))
            return false;
        output_profile_.swap(next);
        scene_.invalidate();
        return true;
#else
        return profile.empty();
#endif
    }
    bool set_vsync(bool enable) override {
        if (enable == vsync_)
            return true;
#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT)
        if (presenter_) {
#ifdef SPIDERUI_UIKIT
            // Core Animation owns presentation pacing on iPadOS.
            return false;
#else
            presenter_->sync(enable);
            for (auto& [id,panel]:panels_)panel->vsync(enable);
            vsync_ = enable;
            scene_.invalidate();
            return true;
#endif
        }
#endif
        if(!exchange_){
            if(!hidden_&&!SDL_SetWindowSurfaceVSync(win(),enable?1:0))return false;
            vsync_=enable;
            return true;
        }
        auto mode = enable ? SDL_GPU_PRESENTMODE_VSYNC : SDL_GPU_PRESENTMODE_IMMEDIATE;
        auto* d = renderer_->device();
        if (!SDL_WindowSupportsGPUPresentMode(d, win(), mode))
            return false;
        if (!SDL_SetGPUSwapchainParameters(d, win(), SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode))
            return false;
#ifdef SPIDERUI_COCOA
        if (!output_profile_.empty())
            detail::tag_surface(win(), output_profile_);
#endif
        for (auto& [id,panel]:panels_)panel->vsync(enable);
        vsync_ = enable;
        scene_.invalidate();
        return true;
    }
    Rect safe_area() override {
        SDL_Rect safe{};
        const auto view = scene_.viewport();
        auto area = view;
        if (SDL_GetWindowSafeArea(win(), &safe) && safe.w > 0 && safe.h > 0)
            area = Rect{safe.x * coordinate_scale_, safe.y * coordinate_scale_, safe.w * coordinate_scale_,
                        safe.h * coordinate_scale_}.clipped(view);
        if (controls_) {
            const auto inset = std::max(0.f, detail::WindowControls::grip_bottom - area.y);
            area.y += inset;
            area.h = std::max(0.f, area.h - inset);
        }
        return area;
    }
    bool pointer_image(Picture image, Picture large, int x, int y) override {
#ifndef SPIDERUI_UIKIT
#ifdef SPIDERUI_COCOA
        if (apple_input_) {
            // Each AppKit window owns its cursor rectangles. Only the key
            // window can install the image. Release any old owner first.
            auto* focused = SDL_GetKeyboardFocus();
            auto* input = apple_input_.get();
            for (auto& [id, child] : panels_)
                if (child->input && child->window() == focused)
                    input = child->input.get();
            if (input != apple_input_.get() || !image) apple_input_->set_cursor({}, {}, 0, 0);
            for (auto& [id, child] : panels_)
                if (child->input && (input != child->input.get() || !image))
                    child->input->set_cursor({}, {}, 0, 0);
            return !image || input->set_cursor(std::move(image), std::move(large), x, y);
        }
#endif
        if (!image) {
            if (pointer_)
                SDL_SetCursor(SDL_GetDefaultCursor());
            pointer_.reset();
            pointer_source_.reset();
            pointer_large_.reset();
            return true;
        }
        if (pointer_ && pointer_source_ == image && pointer_large_ == large && hotspot_x_ == x && hotspot_y_ == y)
            return SDL_GetCursor() == pointer_.get() || SDL_SetCursor(pointer_.get());
        auto make = [](const Picture& bitmap) {
            using Managed = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
            Managed s(nullptr, SDL_DestroySurface);
            if (!bitmap || !bitmap->width || !bitmap->height || bitmap->width > INT_MAX / 4 ||
                bitmap->height > INT_MAX || bitmap->rgba.size() != std::size_t(bitmap->width) * bitmap->height * 4)
                return s;
            s.reset(SDL_CreateSurfaceFrom(int(bitmap->width),
                                          int(bitmap->height),
                                          SDL_PIXELFORMAT_RGBA32,
                                          const_cast<Uint8*>(bitmap->rgba.data()),
                                          int(bitmap->width) * 4));
            return s;
        };
        auto base = make(image), retina = make(large);
        if (!base || (retina && !SDL_AddSurfaceAlternateImage(base.get(), retina.get())))
            return false;
        NativePointer next(SDL_CreateColorCursor(base.get(), x, y), SDL_DestroyCursor);
        if (!next || !SDL_SetCursor(next.get()))
            return false;
        pointer_ = std::move(next);
        pointer_source_ = std::move(image);
        pointer_large_ = std::move(large);
        hotspot_x_ = x;
        hotspot_y_ = y;
        return true;
#else
        (void)image;
        (void)large;
        (void)x;
        (void)y;
        return false;
#endif
    }
    void pointer_visible(bool visible) override {
#ifndef SPIDERUI_UIKIT
        if (hidden_pointer_ == !visible)
            return;
        if (visible ? SDL_ShowCursor() : SDL_HideCursor())
            hidden_pointer_ = !visible;
#else
        (void)visible;
#endif
    }
#ifdef SPIDERUI_UIKIT
    void hold_rotation_frame(bool enabled) override {
        if (uikit_)
            uikit_->hold_rotation_frame(enabled);
    }
#endif
    void show_decorations(bool show) override {
        if (controls_)
            return;
#if defined(__ANDROID__)
        if (fullscreen() == show)
            SDL_SetWindowFullscreen(win(), !show);
#elif !defined(SDL_PLATFORM_IOS)
        if (!(SDL_GetWindowFlags(win()) & SDL_WINDOW_FULLSCREEN)) {
#ifdef SPIDERUI_COCOA
            if (title_ && !show)
                title_->show(false);
#endif
            SDL_SetWindowBordered(win(), show);
            native_theme_.reset();
#ifdef SPIDERUI_COCOA
            if (title_ && show)
                title_->show(true);
#endif
        }
#else
        (void)show;
#endif
    }
#ifdef SPIDERUI_COCOA
    bool set_menus(std::vector<MenuItem> items) override {
        if (!menus_)
            return false;
        menus_->update(std::move(items));
        return true;
    }
#endif
    void close() override { closed_ = true; }
    void set_title(std::string_view title) override {
        SDL_SetWindowTitle(win(), std::string(title).c_str());
        if (controls_)
            scene_.invalidate_surface(0, controls_->backdrop(scene_.viewport()));
#ifdef SPIDERUI_COCOA
        if (title_)
            title_->refresh();
#endif
    }
#ifdef SPIDERUI_UIKIT
    PhotoSelection chosen(PhotoSelection callback) {
        return [weak = std::weak_ptr(inbox_), callback = std::move(callback)](std::vector<PickedPhoto> items) mutable {
            if (auto inbox = weak.lock()) {
                std::lock_guard lock(inbox->mutex);
                inbox->ready.emplace_back([callback=std::move(callback),items=std::move(items)]() mutable {
                    callback(std::move(items));
                });
            }
        };
    }
    void open_photos(PhotoSelection callback, bool multiple) override {
        if (callback)
            uikit_->photos(chosen(std::move(callback)), multiple);
    }
    void open_files(PhotoSelection callback) override {
        if (callback)
            uikit_->pick(false, true, chosen(std::move(callback)));
    }
    void pick(bool folder, std::function<void(std::string)> fn, std::string leaf = {}) {
        auto pending = std::make_shared<Request>(Request{inbox_, std::move(fn), std::move(leaf)});
        uikit_->pick(folder, false, [pending](std::vector<PickedPhoto> files) {
            auto result = files.empty() ? std::string{} : std::move(files.front().path);
            if (!result.empty() && !pending->initial.empty()) {
                const auto at = pending->initial.find_last_of("/\\");
                auto leaf = pending->initial.substr(at == std::string::npos ? 0 : at + 1);
                if (leaf.empty() || leaf == "." || leaf == "..")
                    result.clear();
                else
                    result += "/" + leaf;
            }
            if (auto inbox = pending->inbox.lock()) {
                std::lock_guard lock(inbox->mutex);
                inbox->ready.emplace_back([fn = std::move(pending->deliver), path = std::move(result)] {
                    if (fn)
                        fn(path);
                });
            }
        });
    }
    void open_file(std::function<void(std::string)> fn) override { pick(false, std::move(fn)); }
    void open_folder(std::function<void(std::string)> fn) override { pick(true, std::move(fn)); }
    void save_file(std::string_view name, std::function<void(std::string)> fn) override {
        pick(true, std::move(fn), std::string(name));
    }
#else
    void open_files(PhotoSelection fn) override {
        auto* req = new Request{inbox_, {}, {}, std::move(fn)};
        SDL_ShowOpenFileDialog(selection, req, win(), nullptr, 0, nullptr, true);
    }
    void open_file(std::function<void(std::string)> fn) override {
        SDL_ShowOpenFileDialog(selection, request(std::move(fn)), win(), nullptr, 0, nullptr, false);
    }
    void open_folder(std::function<void(std::string)> fn) override {
        SDL_ShowOpenFolderDialog(selection, request(std::move(fn)), win(), nullptr, false);
    }
    void save_file(std::string_view suggestion, std::function<void(std::string)> fn) override {
        auto* req = request(std::move(fn), suggestion);
        SDL_ShowSaveFileDialog(selection, req, win(), nullptr, 0, req->initial.c_str());
    }
#endif
    void request_capture(std::function<void(Picture)> fn) override {
        capture_ = std::move(fn);
        scene_.invalidate();
    }
    void poll_presenter([[maybe_unused]] const Callbacks& cb) {
#if defined(SPIDERUI_UIKIT) || defined(__ANDROID__)
        // A submitted swapchain image may take several display intervals
        // to replace the old surface after rotation. Only release a native
        // transition cover once the matching GPU work has completed.
        if (pending_frame_ && !renderer_->pending_display() && ready()) {
            auto shown = std::exchange(pending_frame_, std::nullopt);
#ifdef SPIDERUI_UIKIT
            if (uikit_)
                uikit_->presented();
#endif
            if (cb.presented)
                cb.presented(*this, *shown);
        }
#endif
#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT)
        if (presenter_) {
            if (auto sent = presenter_->poll()) {
                if (sent->staged)
                    staged_ = std::move(sent->frame);
                else if (!sent->displayed)
                    scene_.invalidate_surface(0);
#ifdef SPIDERUI_UIKIT
                if (sent->displayed && uikit_ && sent->frame.viewport == scene_.viewport())
                    uikit_->presented();
#endif
                drawable_wait_ = sent->drawable_ms;
                if (auto callback = std::exchange(scheduled_readback_, {}))
                    callback(std::move(sent->capture));
                if (cb.presented && sent->displayed)
                    cb.presented(*this, sent->frame);
            }
        }
#endif
    }
    void paint_primary(const Callbacks& cb, [[maybe_unused]] bool live) {
        if (scene_.viewport().empty() || !ready())
            return;
#if defined(SPIDERUI_UIKIT) || defined(__ANDROID__)
        // The fence can signal during idle. Let poll_presenter publish the
        // matching frame before another paint takes over its metadata.
        if (pending_frame_ && !renderer_->pending_display())
            return;
#endif
#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT)
        const bool replay = !scene_.dirty() && staged_.has_value();
        if (!scene_.dirty() && !replay)
            return;
        const bool ink = presenter_ && !live && !capture_ && !replay && std::chrono::steady_clock::now() < ink_until_;
        // Keep consuming native input and worker results while
        // Core Animation owns every drawable. Paint the newest pose.
        if (presenter_) {
            int width{}, height{};
            if (!presenter_->prepare_drawable(width, height) && !ink) {
                wait_tick_ = true;
                return;
            }
            // Use the exact acquired texture as the size gate. Keep it
            // for the next iteration and rebuild the whole scene once.
            // Repainting an old SDL extent would discard every frame.
            const auto view = scene_.viewport();
            if (width > 0 && height > 0 &&
                (std::lround(view.w * scale_) != width || std::lround(view.h * scale_) != height)) {
                staged_.reset();
                scene_.resize(width / scale_, height / scale_);
                if (cb.layout)
                    cb.layout(*this);
                scene_.invalidate();
                if (!live)
                    return;
                cb.live_resize(*this);
            }
        }
        if (replay && staged_) {
            presenter_->submit(std::move(*staged_), false, false, true);
            staged_.reset();
            return;
        }
#ifdef SPIDERUI_COCOA
        if (!ink && !live && vsync_ && interactive_ && !capture_ && apple_input_ && !apple_input_->frame_ready()) {
            wait_tick_ = true;
            return;
        }
#endif
#else
        if (!scene_.dirty())
            return;
#endif
#ifdef SPIDERUI_UIKIT
        if (!scene_.contacts_active() && !scene_.captured())
            uikit_->accessibility(scene_.accessibility());
#endif
        const auto strip = controls_ ? controls_->backdrop(scene_.viewport()) : Rect{};
        auto frame = scene_.paint(scale_, 0, false, strip);
        if (cb.prepare_frame)
            cb.prepare_frame(*this, frame);
        if (controls_ && std::ranges::any_of(frame.damage, [&](Rect r) { return !r.clipped(strip).empty(); }))
            controls_->paint(frame, scene_.theme(), maximized(), fullscreen(), SDL_GetWindowTitle(win()));
        auto capture = std::exchange(capture_, {});
#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT)
        if (presenter_) {
            scheduled_readback_ = std::move(capture);
            staged_.reset();
            presenter_->submit(std::move(frame), bool(scheduled_readback_), ink);
            return;
        }
#endif
        auto image =
            renderer_->draw(frame, scale_, exchange_ ? win() : nullptr, bool(capture) || (!exchange_ && !hidden_));
        if (frame.on_submit)
            std::exchange(frame.on_submit, {})();
        if (!exchange_ && !hidden_ && !detail::copy_to_window(win(), *image))
            relayout_ = true;
        if (capture)
            capture(std::move(image));
#if defined(SPIDERUI_UIKIT) || defined(__ANDROID__)
        pending_frame_ = std::move(frame);
#else
        pending_frame_.reset();
        if (renderer_->pending_display())
            pending_frame_ = std::move(frame);
        else if (cb.presented)
            cb.presented(*this, frame);
#endif
    }
    void live_frame(const Callbacks& cb) {
        // SDL emits these ticks from AppKit/Win32's nested resize loop.
        // Only the native event pump may enter here. Do not dispatch input
        // or run arbitrary idle work until it returns.
        poll_presenter(cb);
        if (closed_)
            return;
        int w{}, h{};
        if (!SDL_GetWindowSizeInPixels(win(), &w, &h) || w <= 0 || h <= 0)
            return;
        const auto view = scene_.viewport();
        if (std::lround(view.w * scale_) != w || std::lround(view.h * scale_) != h) {
            layout(cb);
            cb.live_resize(*this);
        }
        paint_primary(cb, true);
    }
    int loop(const Callbacks& cb) {
#if defined(SPIDERUI_COCOA) || defined(SPIDERUI_UIKIT) || defined(__ANDROID__)
        auto pencil = [this, tap = cb.pencil_tap, press = cb.pencil_squeeze](bool squeeze) {
            auto& handler = squeeze ? press : tap;
            if (!handler)
                return;
            std::lock_guard lock(inbox_->mutex);
            inbox_->ready.emplace_back([this, handler] { handler(*this); });
        };
#endif
#ifdef __ANDROID__
        stylus_gesture_ = pencil;
#endif
#ifdef SPIDERUI_COCOA
        if (cb.pencil_tap)
            pencil_tap_ = [pencil] { pencil(false); };
        packet_event_ = SDL_RegisterEvents(1);
        if (packet_event_ && packet_event_ != Uint32(-1))
            apple_input_ =
                detail::attach_input(win(), [this](Event e) { return post_packet(std::move(e)); }, pencil_tap_);
        if (cb.menu_action || cb.claims_shortcut)
            menus_ = detail::make_menus(
                [this, handler = cb.menu_action](std::string command) {
                    if (!handler)
                        return;
                    std::lock_guard lock(inbox_->mutex);
                    inbox_->ready.emplace_back(
                        [this, handler, command = std::move(command)] { handler(*this, command); });
                },
                cb.claims_shortcut);
#endif
#ifdef SPIDERUI_UIKIT
        SDL_EnableScreenSaver();
        uikit_ = detail::make_uikit(
            win(), pencil,
            [this](Id id, int direction) {
                std::lock_guard lock(inbox_->mutex);
                inbox_->ready.emplace_back([this, id, direction] { scene_.accessible_action(id, direction); });
            },
            [this, handler = cb.drop_at, legacy = cb.drop](DroppedFile drop) {
                std::lock_guard lock(inbox_->mutex);
                inbox_->ready.emplace_back([this, handler, legacy, drop=std::move(drop)]() mutable {
                    if (handler) handler(*this,std::move(drop));
                    else if (legacy && drop.phase == DroppedFile::Phase::File)
                        legacy(*this, drop.path);
                });
            });
#endif
        if (controls_)
            detail::protect_main_window(win());
        if(placement_)detail::remember_main_window(win(),*placement_);
        if (cb.start)
            cb.start(*this);
        sync_window_theme();
        struct Watch {
            Host* host;
            ~Watch() {
                if (host)
                    SDL_RemoveEventWatch(resize_tick, host);
            }
        } watch{!hidden_ && cb.live_resize && SDL_AddEventWatch(resize_tick, this) ? this : nullptr};
        while (!closed_) {
            if (relayout_)
                layout(cb);
            SDL_Event event;
            // A pending presentation must not park the native input pump.
            // Keep damage in Scene until the previous GPU fence is ready.
            auto timeout = scene_.dirty()
                               ? (!wait_tick_ && ready() ? 0 : 1)
                               : (scene_.contacts_active() || !ready() ||
                                          (pending_frame_ && !(SDL_GetWindowFlags(win()) & SDL_WINDOW_MINIMIZED))
                                      ? 1
                                      : 16);
            if (timeout > 0 && cb.next_tick) {
                using namespace std::chrono;
                auto now = steady_clock::now();
                auto due = cb.next_tick();
                if (due <= now)
                    timeout = 0;
                else if (due < now + milliseconds(timeout))
                    timeout = int(ceil<milliseconds>(due - now).count());
            }
#ifdef SPIDERUI_UIKIT
            if (uikit_ && uikit_->rotating())
                timeout = 8;
            else if (timeout && std::chrono::steady_clock::now() < ink_until_) {
                // SDL's UIKit wait polls in millisecond steps. During an
                // active contact wake directly on a worker publication, but
                // still pump UIKit often enough to receive native points.
                std::unique_lock lock(signal_->guard);
                signal_->notified.wait_for(lock, std::chrono::microseconds(300), [this] { return signal_->queued; });
                timeout = 0;
            }
#endif
            auto next = [&](bool wait) {
                pumping_ = &cb;
                bool got = wait ? SDL_WaitEventTimeout(&event, timeout) : SDL_PollEvent(&event);
                pumping_ = nullptr;
                if (live_error_)
                    std::rethrow_exception(live_error_);
                return got;
            };
            if (next(true)) {
                do {
                    handle(event, cb);
                } while (!closed_ && next(false));
            }
            if (placement_changed_ && !window_drag_ &&
                (!controls_ || !(SDL_GetGlobalMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK))) {
                placement_changed_ = false;
                if (controls_)
                    detail::protect_main_window(win());
                if (placement_)
                    detail::remember_main_window(win(),*placement_);
            }
            if (closed_)
                break;
#ifdef SPIDERUI_COCOA
            // An activation or title-bar click may have no matching SDL edge.
            button_location_.reset();
#endif
            pens_.flush([&](const Event& e) { dispatch(e); });
            for (auto& [id,panel]:panels_)
                panel->pens.flush([&](Event e){e.surface=id;dispatch(e);});
            inbox_->drain();
            if (relayout_)
                layout(cb);
            poll_presenter(cb);
            if (closed_)
                break;
            if (cb.idle)
                cb.idle(*this);
            if (closed_)
                break;
            update_text();
            sync_window_theme();
            scene_.tick();
            for(auto& [id,panel]:panels_)panel->draw(*this, cb);
            wait_tick_ = false;
#ifdef SPIDERUI_UIKIT
            if (uikit_ && uikit_->rotating()) {
                scene_.invalidate_surface(0);
                continue;
            }
#endif
            if (pending_frame_ && !scene_.dirty() && renderer_->retry_display(win())) {
#if !defined(SPIDERUI_UIKIT) && !defined(__ANDROID__)
                auto displayed = std::exchange(pending_frame_, std::nullopt);
                if (cb.presented)
                    cb.presented(*this, *displayed);
                if (closed_)
                    break;
#endif
            }
            paint_primary(cb, false);
        }
        if(placement_)detail::remember_main_window(win(),*placement_);
        return 0;
    }
};
} // namespace
int run(const WindowOptions& options, Callbacks cb) {
    Host host(options);
    return host.loop(cb);
}
int run(const WindowOptions& options,Callbacks cb,WindowPlacement& placement) {
    Host host(options,&placement);
    return host.loop(cb);
}
} // namespace spiderui

#pragma once
#include "ui.hpp"

namespace spiderui {
enum class Backend { Automatic, Metal, Vulkan };
// A photo provider owns its URL only during the callback. Hold the lease
// through asynchronous import and copy the contents for long-term storage.
struct PickedPhoto {
    std::string path;
    std::shared_ptr<void> temporary;
};
using PhotoSelection = std::function<void(std::vector<PickedPhoto>)>;
struct WindowOptions {
    std::string title{"spiderUI"};
    int width{1100}, height{730};
    Backend backend{Backend::Automatic};
    bool vsync{true};
    bool hidden{};
    bool low_latency{}; // limit the presentation queue during interactive editing
    bool suppress_metal_hud{}; // UIKit only. Leave the system-wide developer setting untouched.
    bool center_title{};       // AppKit. Preserve the native window title for window lists.
    bool client_frame{};       // Desktop. Paint the title and glass controls over the client area.
};
// Auxiliary windows participate in the same scene as the main surface.
// Positions use desktop coordinates, dimensions use logical UI points.
struct PanelWindow {
    Id id{};
    Rect bounds;
    std::string title;
    bool glass{true};
    bool operator==(const PanelWindow&) const = default;
};
struct Desktop {
    Point origin{};
    std::vector<Rect> work_areas;
    // Some compositors own placement. They can create independent windows
    // but do not expose or accept desktop coordinates.
    bool compositor_positions{};
    bool can_detach() const { return compositor_positions || !work_areas.empty(); }
    // Keep a reachable title bar across unplug, display rearrangement and
    // restored negative origins. Movement may still straddle two screens.
    Rect reachable(Rect bounds) const;
};
class Window {
public:
    virtual ~Window() = default;
    virtual Scene& scene() = 0;
    virtual bool set_vsync(bool) = 0; // false if unsupported, existing mode retained
    virtual bool vsync() const = 0;
    virtual std::string_view driver() const = 0;
    virtual bool fullscreen() const { return false; }
    virtual bool maximized() const { return false; }
    virtual double drawable_wait_ms() const { return 0; }
    virtual float scale() const = 0;
    // The default swapchain accepts sRGB. With an explicit output ICC profile
    // the caller supplies device RGB. An empty profile restores the default.
    virtual std::vector<std::uint8_t> display_profile() const { return {}; }
    virtual bool set_output_profile(std::span<const std::uint8_t> icc) { return icc.empty(); }
    // Surface 0 selects the main window. A detached panel may use a different
    // monitor, backing scale and ICC profile even when sharing the same scene.
    virtual float surface_scale(Id) const { return scale(); }
    virtual std::vector<std::uint8_t> surface_profile(Id surface) const {
        return surface ? std::vector<std::uint8_t>{} : display_profile();
    }
    virtual bool set_surface_profile(Id surface, std::span<const std::uint8_t> icc) {
        return surface ? icc.empty() : set_output_profile(icc);
    }
    virtual Rect safe_area() { return scene().viewport(); }
    // A null image restores the platform pointer. Coordinates are in
    // logical pixels of the primary image, independent of the Retina variant.
    virtual bool pointer_image(Picture, Picture, int, int) { return false; }
    virtual void pointer_visible(bool) {}
    virtual void show_decorations(bool) {}
    // Keep the previous image stationary during a system orientation animation.
    virtual void hold_rotation_frame(bool) {}
    // Optional integration with the platform menu bar. Shortcut text is
    // informational. The host continues to resolve actual key events.
    virtual Desktop desktop() const { return {}; }
    virtual void panel_windows(std::span<const PanelWindow>) {}
    // Number of primary desktop units occupied by one local point.
    virtual float panel_scale(Id) const { return 1.f; }
    virtual void panel_hint(Rect) {}
    virtual void raise_panel(Id) {}
    virtual bool set_menus(std::vector<MenuItem>) { return false; }
    // Request an idle callback from a worker. The token outlives the window
    // and becomes inert after teardown. Never use Window itself off-thread.
    virtual std::function<void()> waker() { return {}; }
    virtual void close() = 0;
    virtual void set_title(std::string_view) = 0;
    // Empty selection means cancellation. A failed item keeps its position
    // with an empty path so partial imports can report the unavailable photo.
    virtual void open_photos(PhotoSelection done, bool /*multiple*/ = true) { if (done) done({}); }
    virtual void open_file(std::function<void(std::string)>) = 0;
    virtual void open_files(PhotoSelection done) {
        open_file([done=std::move(done)](std::string name) {
            std::vector<PickedPhoto> files;
            if (!name.empty()) files.push_back({std::move(name), {}});
            if (done) done(std::move(files));
        });
    }
    virtual void save_file(std::string_view suggestion, std::function<void(std::string)>) = 0;
    virtual void open_folder(std::function<void(std::string)>) = 0;
    // Runs on the window thread when the event pump exits, including error
    // exits, before the native video runtime and GPU surfaces are released.
    // The handler must not throw or wait for any further window callbacks.
    virtual void on_shutdown(std::function<void()>) {}
    virtual void request_capture(std::function<void(Picture)>) = 0;
};
struct DroppedFile {
    std::string path;
    Point position;
    Id surface{};
    // A provider can offer a temporary file instead of a durable URL.
    // Keep this token while reading and copy before storing a persistent reference.
    std::shared_ptr<void> temporary;
    enum class Phase { File, Hover, Leave };
    Phase phase{Phase::File};
    // Consecutive File events in source order, counted before delivery.
    // A single-file target can reject a selection without opening item 0.
    std::size_t count{1}, index{};
    // Time the user released the drag, before an asynchronous file provider
    // downloaded it. A transient target can reject files from a prior visit.
    std::chrono::steady_clock::time_point accepted_at{};
};
struct Callbacks {
    std::function<void(Window&)> start, layout, idle;
    std::function<bool(Window&, const Event&)> key;
    std::function<void(Window&, DroppedFile)> drop_at;
    std::function<void(Window&, std::string_view)> drop;
    std::function<bool(Window&)> close_requested;
    std::function<void(Window&, bool)> focus_changed;
    std::function<void(Window&, const Frame&)> presented;
    std::function<void(Window&, std::string_view)> menu_action;
    std::function<void(Window&)> pencil_tap, pencil_squeeze, background;
    std::function<void(Window&, Id)> panel_closed;
    std::function<void(Window&)> display_changed;
    std::function<void(Window&, Frame&)> prepare_frame;
    // Run on the window thread, before submitting an auxiliary surface.
    // The last argument is true on creation or after a monitor/profile change.
    // Only edit frame data here. Do not change the set of open panels.
    std::function<void(Window&, Id, Frame&, bool)> prepare_panel_frame;
    // Fired once a panel publishes its submitted frame, excluding discarded
    // drawables on resize. This callback cannot mutate the panel collection.
    std::function<void(Window&, Id)> panel_presented;
    // AppKit only. A pure ownership query for printable Command chords.
    // The key callback still dispatches the command, exactly once.
    std::function<bool(Key, unsigned)> claims_shortcut;
    // Earliest host animation tick. The normal idle wait is an upper bound.
    std::function<std::chrono::steady_clock::time_point()> next_tick;
    // A native sizing loop can hold the regular event pump. Reflow the
    // scene without running unrelated idle tasks inside that loop.
    std::function<void(Window&)> live_resize;
};
// Call from the main thread. All callbacks, including file selection, run there.
int run(const WindowOptions&, Callbacks);
// Exercises the same GPU pipeline without creating a visible window.
class Offscreen {
    struct Impl;
    std::unique_ptr<Impl> p_;

public:
    explicit Offscreen(Backend backend = Backend::Automatic);
    ~Offscreen();
    Picture render(const Frame&, float scale = 1);
    void submit(const Frame&, float scale = 1);
    void wait_idle();
    std::string_view driver() const;
};
} // namespace spiderui

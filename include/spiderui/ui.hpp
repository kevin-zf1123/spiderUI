#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spiderui {

using Id = std::uint64_t; // zero is the window
struct Point {
    float x{}, y{};
    friend bool operator==(const Point&, const Point&) = default;
};
struct Rect {
    float x{}, y{}, w{}, h{};
    bool empty() const;
    bool contains(Point) const;
    Rect clipped(Rect) const;
    Rect united(Rect) const;
    Rect inset(float margin) const;
    friend bool operator==(const Rect&, const Rect&) = default;
};
// Basis vectors and translation in window points. Positive Y points down.
struct Affine {
    Point x{1, 0}, y{0, 1}, offset{};
    Point map(Point) const;
    Point unmap(Point) const;
    friend bool operator==(const Affine&,const Affine&)=default;
    Rect bounds(Rect) const;
};
struct Color {
    float r{}, g{}, b{}, a{1};
    friend bool operator==(const Color&,const Color&)=default;
    static constexpr Color rgb(unsigned hex, float alpha = 1) {
        return {float((hex >> 16) & 255) / 255, float((hex >> 8) & 255) / 255, float(hex & 255) / 255, alpha};
    }
};
enum class Theme { Light, Dark };
constexpr Color caption_ink(Theme theme, float alpha = 1) {
    return Color::rgb(theme == Theme::Dark ? 0xffffff : 0, alpha);
}
struct Palette {
    Color background, panel, elevated, ink, secondary, edge, accent, on_accent, hover;
};
Palette palette(Theme);

enum class Axis { Horizontal, Vertical };
// Positive lengths are fixed points. Negative values are shares of space left over.
std::vector<Rect> split(Rect area, Axis, float gap, std::span<const float> lengths);
struct Image;
using Picture = std::shared_ptr<const Image>;

// Compute kernels are compiled into the host, never supplied by document
// data. Bindings are three sampled RGBA8 images, one write-only RGBA8 image
// and one uniform block. The host owns the immutable code for its lifetime.
struct ImageKernel {
    const void* code{};
    std::size_t bytes{};
    unsigned group_x{8}, group_y{8};
};
struct ImageStep {
    const ImageKernel* kernel{};
    std::uint32_t source{}, base{}, mask{}, output{};
    std::vector<std::uint32_t> uniforms;
    // Some scans write a short contiguous run per invocation.
    unsigned span_x{1}, span_y{1};
};
struct ImagePlan {
    static constexpr unsigned max_slots = 12;
    std::vector<Picture> inputs;
    std::vector<ImageStep> steps;
    // Only invoked when a backend cannot create the requested pipeline.
    std::function<void(std::span<std::uint8_t>)> fallback;
};
struct Image {
    std::uint32_t width{}, height{};
    std::vector<std::uint8_t> rgba; // tightly packed, straight alpha
    std::uint64_t color_space{};    // host-defined, 0 for interface sRGB
    Image(std::uint32_t width, std::uint32_t height);
    // A computed picture has no host readback. The last pass becomes the
    // texture sampled by the ordinary image, glass and color proof draws.
    explicit Image(ImagePlan);
    std::shared_ptr<const ImagePlan> compute;
};

// The host still resolves key chords. Roles replace Cocoa's own competing
// equivalents and put application commands in their platform locations.
enum class MenuRole { None, Settings, CloseDocument, Quit };
struct MenuItem {
    std::string title, action, shortcut;
    bool enabled{true}, selected{};
    std::vector<MenuItem> children;
    MenuRole role{MenuRole::None};
    bool operator==(const MenuItem&) const = default;
};
enum class Kind { Group, Panel, Label, Button, Slider, Dropdown, Canvas, Modal, TextField };
enum class Input {
    Down,
    Move,
    Up,
    Cancel,
    Wheel,
    PenAxis,
    PenButton,
    KeyDown,
    KeyUp,
    Text,
    Composition,
    Enter,
    Leave,
    Focus,
    Blur,
    Action,
    Change,
    Dismiss,
    WindowBlur,
    WindowFocus,
    Pan,
    Magnify,
    Rotate,
    Swipe,
    SmartMagnify,
    ProximityIn,
    ProximityOut,
    Context
};
enum class Device { Mouse, Touch, Pen, Eraser, Keyboard, Trackpad };
// Measure from the press in logical points. A drag starts once travel exceeds this radius.
constexpr float drag_threshold(Device device) {
    return device == Device::Pen || device == Device::Eraser ? 9.f : device == Device::Touch ? 7.f : 5.f;
}
enum class Key : std::int32_t {
    None = 0,
    Return = 13,
    Space = 32,
    Tab = 9,
    Backspace = 8,
    Escape = 27,
    Left = 256,
    Right,
    Up,
    Down,
    Home,
    End,
    Delete,
    PageUp,
    PageDown,
    F1,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
    F10,
    F11,
    F12,
    Control,
    Shift,
    Alt,
    Command
};
enum Modifier : unsigned { Shift = 1, Control = 2, Alt = 4, Command = 8 };
struct Event {
    Input type{};
    Device device{Device::Mouse};
    std::uint64_t pointer{}, time_ns{};
    Point position{}, wheel{}; // window points, positive wheel Y moves up
    float pressure{1}, tilt_x{}, tilt_y{}, rotation{}, tangential{};
    unsigned modifiers{}, buttons{};
    unsigned button{};
    bool pressed{};
    Key key{}; // printable keys use uppercase ASCII
    std::string text;
    bool repeat{};
    std::uint64_t pen_packet{}; // per-device sequence of original contact packets
    unsigned pen_vendor{};
    double input_age_ms{}; // platform event timestamp to dispatch, when available
    unsigned clicks{}; // Native mouse count or inferred pen-tip tap count on contact edges.
    Id surface{}; // Native drawing surface. Zero denotes the main window.
    unsigned pen_product{}; // HID product if known, zero for an unidentified model
    unsigned pen_tablet{}; // vendor-specific tablet hint, not a hardware serial
    bool pen_rotation{}; // rotation axis reported by this pointing device
    // Measured points and callbacks in the source deliveries represented
    // here, including positions that did not change any SDL axis. Zero if
    // the host provides no counts or this continues an earlier delivery.
    std::uint64_t pen_samples{}, pen_batches{};
};
enum class Align { Left, Center, Right };
enum class Sampling { Linear, Nearest };
struct Glass {
    float bevel{11}, thickness{16}, distance{8}, index{1.5f}, dispersion{0.026f};
    float frost{3}, caustic{0.5f}, highlight{0.65f};
    unsigned samples{4}; // samples along the curved edge, per output pixel
    float tension{.82f}; // 0 = round fillet, 1 = raised meniscus
    unsigned wavelengths{3}; // D65 integration nodes, 3, 5 or 15
    // Additional blur in points and the tint opacity for nested controls.
    float control_blur{2.5f}, control_opacity{.48f};
    friend bool operator==(const Glass&, const Glass&) = default;
};
struct Ray {
    double offset{}, transmittance{};
    bool internal_reflection{};
};
// Signed displacement through the raised rim and its flat exit face.
Ray trace(const Glass&, double distance_from_edge, double refractive_index);
struct OpticalProfile {
    float reach{};
    // Row zero holds red/green/blue displacements and irradiance. Remaining
    // rows pack four additional ray offsets per depth, in increasing index.
    std::vector<std::array<float, 4>> samples;
    unsigned rows{1};
    std::size_t columns() const { return samples.size()/rows; }
};
OpticalProfile bake(const Glass&, float pixels_per_point);

enum class Primitive { Box, Text, Image, Glass, Multiply, MaskOutline };
struct GlassCircle {
    Point center;
    float radius{}, opacity{1};
    friend bool operator==(const GlassCircle&,const GlassCircle&)=default;
};
// A round-ended stroke about a circle. Angles are in radians, clockwise
// from +x in window coordinates. A negative sweep reverses the direction.
struct ArcBand {
    Point center;
    float radius{}, start{}, sweep{}, width{};
    friend bool operator==(const ArcBand&,const ArcBand&)=default;
    Point axis() const;
    Point limit() const;
};
// For a single droplet, spread gives the contact length scale in points
// at the nearest vertical and horizontal walls. Compression points toward
// the obstacle. Its length is the fractional squeeze, from zero to 0.5.
struct LiquidContact {
    Point spread{}, compression{};
    friend bool operator==(const LiquidContact&, const LiquidContact&) = default;
};
// A positive-inside contour, shared by hit testing, plain frames and optical
// rendering. Smooth unions form a neck. Smooth intersections form a meniscus
// against any of the four container walls.
struct Contour {
    // Matches the circle uniforms in ui.frag. Larger sets use consecutive passes.
    static constexpr std::size_t batch = 12;
    std::array<GlassCircle, batch> circles{};
    std::size_t count{};
    float blend{};
    Rect walls{};
    float curvature{};
    std::optional<ArcBand> arc;
    std::optional<LiquidContact> contact;
    friend bool operator==(const Contour&,const Contour&)=default;
    Rect bounds() const;
    float depth(Point) const;
    bool contains(Point at) const { return depth(at) >= 0; }
    void add(GlassCircle);
};
// A zero sweep makes a round cap. A full turn or more makes a closed ring.
Contour arc_band(Point center, float radius, float start, float sweep, float width);
using GlassCluster = Contour;
// A circular section clipped by the container. The free radius is solved from
// the requested area, including the overlap of the two caps in a corner.
Contour droplet(Point center, float radius, Rect walls, Point adhesion, float curvature);
enum class PaperFace : unsigned { Front = 1, Through, Back };
struct Draw {
    Primitive kind{};
    Rect rect, clip;
    Color fill, border;
    float radius{}, stroke{}, font_size{};
    Align align{};
    std::string text;
    Picture image;
    Sampling sampling{};
    Glass glass{};
    Affine transform{};
    std::uint64_t color_space{};
    std::shared_ptr<const GlassCluster> cluster;
    // Opaque, uniform backgrounds have no texture or damage dependencies.
    Color glass_base{0, 0, 0, 0};
    // Clip-space W at (u,v) is dot({u,v,1}, weight). Affine by default.
    std::array<float, 3> weight{0, 0, 1};
    // Fold distance, bend radius, skew and face of a cylindrical sheet.
    std::array<float, 4> fold{};
    // Optional RGB display LUT for image draws. Blue slices run left to
    // right, eight per row. Within a square slice red is X and green is Y.
    // Alpha is always sampled from the original image.
    Picture color_cube{};
    bool control_glass{};
    unsigned vertices() const { return fold[3] ? 146u : 4u; }
};
struct PanelGlass {
    Glass optics;
    Color tint, background;
};
struct Frame {
    Rect viewport;
    float scale{1};
    std::vector<Rect> damage;
    std::vector<Draw> draws;
    bool transparent{}; // composited over a native window material
    // Optional timing probe. The rendering thread invokes it once after
    // submitting the prepared scene to the GPU. It may not access the UI.
    std::function<void()> on_submit{};
    std::optional<PanelGlass> panel_glass{};
};
class Painter {
    Frame& frame_;
    Rect clip_;

public:
    Painter(Frame& frame, Rect clip) : frame_(frame), clip_(clip) {}
    float scale() const { return frame_.scale; }
    bool has_material() const { return frame_.panel_glass.has_value(); }
    // Snap shared edges in the target window's backing pixels. Thin nonempty
    // intervals cover at least one pixel even on a 1x external monitor.
    Rect pixel_bounds(Rect) const;
    Rect clip() const { return clip_; }
    Painter clipped(Rect r) const { return {frame_, clip_.clipped(r)}; }
    void box(Rect, Color, float radius = 0, Color border = {}, float stroke = 0, std::uint64_t color_space = 0);
    void glass(Rect, Color tint, float radius, const Glass&, Color uniform_base = {0, 0, 0, 0});
    // Nested controls share the host's panel material. If no material
    // was requested, use the caller's ordinary solid fill.
    void control(Rect, Color fill, float radius, bool colored = false, Color border = {}, float stroke = 0);
    void capsule(Rect, Color fallback);
    Color contrast_ink(Rect, Color fallback) const;
    void contrast_text(Rect, std::string_view, Color fallback, float size = 13, Align = Align::Left);
    // Smoothly merge nearby lenses, sharing one refracted backdrop per cluster.
    void glass_shape(const Contour&, Color tint, const Glass&);
    void shape(const Contour&, Color fill, Color edge = {}, float stroke = 0);
    void glass_circles(std::span<const GlassCircle>, float blend, Color tint, const Glass&);
    void vertical_text(Rect, std::string_view, Color, float size = 13);
    void text(Rect, std::string_view, Color, float size = 13, Align = Align::Left);
    // Trace the alpha silhouette, including holes, at a constant display width.
    void mask_outline(Rect, Picture, const Affine&, float phase);
    void projected_outline(Picture, const std::array<double, 9>&, float phase);
    void multiply(Rect, Picture, float opacity = 1, Sampling = Sampling::Linear);
    void line(Point from, Point to, Color ink, float width = 1);
    // An optional host-defined source tag allows two images in one frame to
    // use different color transforms without modifying their shared pixels.
    void transformed_image(Rect, Picture, const Affine&, Color tint = {1, 1, 1, 1},
                           Sampling = Sampling::Linear, std::uint64_t source = 0);
    // Row-major homogeneous map from the normalized image square to window
    // points. Perspective-correct sampling is shared by the two triangles.
    // The GPU clips the region behind W=0. Matrix scale must preserve its sign.
    void projected_image(Picture, const std::array<double, 9>&, float opacity = 1,
                         Sampling = Sampling::Linear, bool multiply = false, std::uint64_t source = 0);
    void image(Rect, Picture, float opacity = 1, Sampling = Sampling::Linear);
    // Positions are fractions of the paper height. Each side can have
    // independent artwork. The back turns with the physical sheet.
    void paper(Rect, Picture, const Affine&, float fold, float radius, float skew, PaperFace, float opacity = 1);
};

class Scene;
struct Widget {
    Id id{}, parent{};
    Kind kind{Kind::Group};
    Rect bounds; // local to parent
    int z{};
    std::string text, tip;
    std::vector<std::string> items;
    double minimum{}, maximum{1}, value{};
    bool enabled{true}, visible{true}, selected{}, translucent{};
    float radius{7}, font_size{13};
    Align align{Align::Left};
    std::function<void(Scene&, Id, const Event&)> on_event;
    std::function<void(Painter&, Rect)> paint;
    std::function<bool(Point, Rect)> hit_test; // window coordinates inside the clipped bounds
    bool capture_keys{}; // a focused shortcut recorder receives raw key presses, including Tab and Escape
    bool plain{};        // unframed button, or modal popover without background dimming
    std::string accessible_name;
    // Optional local bounds of the visible content inside a larger canvas.
    Rect accessible_content;
    bool accepts_trackpad{};    // precise pan, magnify, twist, swipe and smart zoom
    bool glass_on_background{}; // panel sits directly on the window backdrop
    bool context_menu{}; // Secondary click or a stationary touch sends Input::Context.
    Id surface{}; // Set on roots only. Children inherit the root's surface.
    // Opt in on a Canvas to reserve one finger for an independent control
    // while pen or mouse input continues on another widget.
    bool independent_touch{};
    // Dropdowns can reserve wheel and pen/touch flicks on the closed
    // control. A drag previews a choice, releasing commits one Change.
    bool flip_choices{};
    std::vector<Color> swatches; // a transparent entry represents no label
    bool swatch_only{};
    std::uint64_t swatch_color_space{};  // the label and border remain interface colors
    bool system_drag_handle{}; // drag a compositor-positioned window by this surface region
    // Optional extra painting area in surface coordinates for a root canvas.
    // Pointer input, accessibility and children still use the widget bounds.
    Rect paint_extent{};
    // Custom canvases can invalidate just their cursor or stroke on hover,
    // focus and contact changes. Explicit invalidate() still paints normally.
    bool local_contact_damage{};
    bool control_glass{}, adaptive_ink{};
    bool monochrome_ink{}; // One theme color for the entire caption, independent of the underlying image.
};

// Contacts are ordered by the same pointer IDs in both spans. A new
// simultaneous finger begins a new group. The first lift ends the group.
struct TouchGesture {
    Input phase;
    std::span<const Point> start, current;
    std::chrono::steady_clock::duration elapsed;
    Id surface{};  // Both spans use this window's local coordinates.
};
struct AccessibleItem {
    Id id{};
    Kind kind{};
    Rect bounds;
    std::string name, value;
    bool enabled{}, selected{};
    bool operator==(const AccessibleItem&) const = default;
};
struct TapOptions {
    std::chrono::milliseconds duration{380};
    float travel{14};
};
class Scene {
    struct Impl;
    std::unique_ptr<Impl> p_;

public:
    Scene();
    ~Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    // Independent local coordinates, clipping and damage per native surface.
    // Focus, capture and modal ownership remain shared across the workspace.
    void resize(float width, float height, Id surface=0);
    Rect viewport(Id surface=0) const;
    // Bound menus and dropdowns to the usable part of a surface.
    // A resize resets this area to the viewport.
    void set_popup_area(Rect area, Id surface=0);
    Id surface_of(Id widget) const;
    void release_surface(Id surface);
    void invalidate_surface(Id surface);
    void invalidate_surface(Id surface, Rect region);
    void set_theme(Theme);
    Theme theme() const;
    void set_glass(Glass);
    // Applies to glass panels and controls, leaving accent states distinct.
    void set_glass_tint(std::optional<Color>);
    Glass glass() const;
    void put(Widget); // parent must exist, replaces by ID without changing insertion order
    void remove(Id);  // removes descendants and detaches input ownership
    void clear();
    bool contains(Id) const;
    const Widget& get(Id) const;
    Rect bounds(Id) const; // window coordinates
    void set_bounds(Id, Rect);
    // Only the children move. A larger content height enables the wheel
    // and a draggable right-edge scroll indicator in a panel or group.
    void set_vertical_scroll(Id, float content_height, float offset, float points_per_step = 30);
    float scroll_y(Id) const;
    void set_text(Id, std::string);
    void set_value(Id, double);
    void set_visible(Id, bool);
    void set_enabled(Id, bool);
    void set_selected(Id, bool);
    void raise(Id);
    void focus(Id);
    Id focused() const;
    Id captured() const;
    // Programmatic cancellation retains keyboard focus and reports the
    // initiating pointer and device to the captured widget.
    // Stop long-press recognition once a custom widget has committed to a drag.
    // The original contact keeps its capture and still receives its release.
    // Pressing an explicit drag grip takes precedence over ancestor scrolling.
    void claim_drag();
    // Give an enabled ancestor the rest of this pointer sequence without
    // synthesizing a second press or activating the original button.
    bool transfer_drag(Id ancestor);
    void cancel_context_press();
    void cancel_capture();
    bool mouse_captured() const;
    bool contacts_active() const;
    Id hit(Point, Id surface=0) const;
    // Coordinates are local to the owner's window, including detached panels.
    // A menu closes before invoking the callback, which may replace the owner.
    void context_menu(Id owner,Point anchor,std::vector<MenuItem>,std::function<void(std::string_view)>);
    Rect popup_bounds() const;
    Id popup() const;
    Id modal() const;
    std::vector<AccessibleItem> accessibility() const;
    bool accessible_action(Id, int direction = 0);
    void dismiss();
    // A second finger cancels a tentative one-finger contact. A gesture
    // completes only when every finger is lifted within the supplied limits.
    void set_touch_enabled(bool);
    bool touch_enabled() const;
    void prefer_pen(bool enable);
    // Return true after taking ownership of a gesture to suppress its tap.
    // A consumed event leaves focus, pointer capture and widgets unchanged.
    // Hosts can preserve input order across asynchronous command boundaries.
    void on_input(std::function<bool(const Event&)>);
    void on_touch_gesture(std::function<bool(const TouchGesture&)>);
    void on_multi_tap(std::function<void(unsigned)>, TapOptions = {});
    bool dispatch(const Event&);
    void tick(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

    void invalidate();
    void invalidate(Id);
    void invalidate(Id, Rect local_region);
    bool dirty(Id surface=0) const;
    Frame paint(float pixels_per_point = 1, Id surface=0, bool system_glass=false);
    // An overlay drawn by the host samples this region as a unit. Damage
    // outside the region does not force the overlay to be redrawn.
    Frame paint(float pixels_per_point, Id surface, bool system_glass, Rect overlay);
};
} // namespace spiderui

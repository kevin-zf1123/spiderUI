# spiderUI

[中文](docs/zh/README.zh.md) · [Public types](include/spiderui/ui.hpp) · [Window API](include/spiderui/window.hpp) · [Gallery](examples/gallery.cpp) · [BSD 3-Clause License](LICENSE)

spiderUI is a C++20 retained widget library. The application owns its models and sends drawing commands to a window-local scene. SDL3 provides window surfaces, input and GPU access. The library owns layout primitives, input dispatch, widgets, painting, glass optics and per-window GPU resources.

## Build the library and gallery

Use CMake 3.25 or newer, a C++20 compiler, a target build of SDL3 3.4 with the GPU subsystem, and either a host installation of glslang or compiled `ui.vert.spv`, `ui.frag.spv` and `paint.frag.spv` in `SPIDERUI_SPIRV_DIR`. Apple builds also need the host `spirv-cross` executable. Linux and FreeBSD builds use pkg-config, FreeType, HarfBuzz and Fontconfig. Install fonts for the scripts your application displays.

```sh
cmake -S . -B build/mac -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_PREFIX_PATH="$PWD/build/sdk" \
  -DCMAKE_INSTALL_PREFIX="$PWD/build/sdk" \
  -DSPIDERUI_EXAMPLES=ON -DSPIDERUI_TESTS=ON
cmake --build build/mac --target install
build/mac/spiderui_gallery
ctest --test-dir build/mac -R '^spiderui_(scene|dock|floating|switch|placement|catalog|optics|pen|gpu|fixed_text)$' --output-on-failure
```

The example assumes that CMake can already find SDL3 in the SDK prefix or on the system. To use a separate target SDK, pass `-DSDL3_DIR=/path/to/lib/cmake/SDL3`. When building SDL3 for a Metal-only application, build its video and GPU subsystems and configure it with `-DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF`. Shader compilation runs during the library build. The installed package contains the library, headers and CMake targets.

| Host | Default GPU | Text rendering | Requirements at runtime |
| --- | --- | --- | --- |
| macOS | Metal | Core Text | A Metal device and a window session. The gallery also accepts `--vulkan` when a Vulkan loader and driver are available. |
| iOS and iPadOS | Metal | Core Text | Use an iOS build of SDL3, SDL's application entry point and an appropriately signed application bundle. |
| Windows | Vulkan | GDI | A Vulkan driver and matching SDL3 runtime when dynamically linked. |
| Android | Vulkan | Android Canvas | Use SDLActivity and include the [Java text adapter](android/org/spiderui/TextRenderer.java) in the app. |
| Linux and FreeBSD | Vulkan | FreeType, HarfBuzz, Fontconfig | SDL3 must include the active Wayland or X11 video driver. An Xfce session uses its underlying display protocol. |

For iOS, use a distinct build directory and pass `-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos -DCMAKE_OSX_ARCHITECTURES=arm64`. The [gallery entry point](examples/gallery.cpp) includes `SDL_main.h` for that target. For Linux and FreeBSD, set `SDL_VIDEO_DRIVER=x11` or `SDL_VIDEO_DRIVER=wayland` to select a session explicitly. Device creation reports an error when the requested GPU backend is unavailable.

### Android text

Cross-compile SDL3 and spiderUI for the same ABI with the Android NDK toolchain. Add the installed `share/spiderUI/android` directory to the app's Java source set. If you use code shrinking, keep `org.spiderui.TextRenderer` and its public static methods. The native code loads this class through the SDL activity. Android supplies font fallback and shapes UTF-8 labels.

### Simulator with an Apple2 GPU family

The simulator can report Apple2 even when the physical device supports newer Metal features. For this simulator only, [prepare_simulator_sdl.py](tools/prepare_simulator_sdl.py) copies an unmodified SDL 3.4.22 source tree to a new directory. The modified Metal backend accepts the simulator family and uses the older draw overload when the first instance is zero. This covers the nonindexed draws used by this library. Keep this SDK separate from device and desktop builds.

```sh
python3 tools/prepare_simulator_sdl.py "$SDL_SOURCE" build/simulator-source
cmake -S build/simulator-source -B build/simulator-sdl -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 \
  -DCMAKE_BUILD_TYPE=Release -DSDL_STATIC=ON -DSDL_SHARED=OFF -DSDL_TESTS=OFF \
  -DCMAKE_INSTALL_PREFIX="$PWD/build/simulator-sdk"
cmake --build build/simulator-sdl --target install
```

Configure spiderUI in another build directory using the same system name, sysroot, architecture and deployment target. Pass the simulator SDK directory as the search prefix and the install prefix.

## Consume the installed package

```cmake
find_package(spiderUI 0.8.0 CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE spiderUI::spiderUI)
```

Give the consumer build the SDK prefix in `CMAKE_PREFIX_PATH`. CMake also locates the matching SDL3 and platform font dependencies. The package has no application headers, source checkout paths or document types in its public interface.

```cpp
#include <spiderui/window.hpp>

int main() {
    using namespace spiderui;
    Callbacks callbacks;
    callbacks.layout = [](Window& window) {
        auto& scene = window.scene();
        scene.clear();
        scene.put({1, 0, Kind::Panel, {12, 12, 240, 72}});
        Widget button{2, 1, Kind::Button, {12, 14, 216, 44}};
        button.text = "Change theme";
        button.on_event = [](Scene& s, Id, const Event& e) {
            if (e.type == Input::Action)
                s.set_theme(s.theme() == Theme::Dark ? Theme::Light : Theme::Dark);
        };
        scene.put(button);
    };
    return run({}, callbacks);
}
```

## Scene and input ownership

Call `run` on the main thread and mutate the scene there. Window callbacks, including file chooser completion, run on that thread. The optional `Frame::on_submit` probe runs on the thread that submits GPU work. Move slow work out of callbacks and poll for results from `Callbacks::idle`. The application keeps the data captured by widget handlers alive until those handlers have been detached. Closing a window discards outstanding chooser completions.

Use `Callbacks::next_tick` to give the event loop a steady-clock deadline for playback or animation. Return `time_point::max()` while inactive. Earlier input can still trigger an idle callback.

A widget ID is unique within its scene. Parent 0 is the window. Bounds are local to the parent in logical points. Children clip to all visible ancestors. `z` orders siblings and `raise` moves an item above peers at the same level. Use `split` for fixed and weighted tracks, then place a single panel or nest panels within a group. A root modal receives input ahead of the underlying scene. Dropdown lists open above the scene. Buttons, sliders, text fields, keyboard focus and delayed tips share the event route.

A root canvas can extend its paint area under adjacent panels. Set `Widget::paint_extent` in surface coordinates. Hit testing, child layout and accessibility keep the ordinary widget bounds. For a canvas that repaints its own cursor and ink, enable `Widget::local_contact_damage`. Hover, focus and pointer transitions then leave invalidation to the host. Call `Scene::invalidate(id, local)` in widget coordinates or `Scene::invalidate_surface(surface, region)` in surface coordinates. Include the old and new cursor bounds.

Use `scene.set_vertical_scroll(panel, content_height, offset, points_per_step)` on a panel or group. Sizes are in logical points. Keep fixed headings outside the scrolling group. Read `scene.scroll_y(panel)` before replacing a scene to restore its offset later. When content extends beyond the viewport, a narrow strip on the trailing edge accepts pen, touch or mouse drags. A wheel event first reaches an open list. Otherwise, nested scroll regions pass remaining movement at a boundary to their parent. Changing the offset invalidates the group's visible area and clips child painting, focus and hit tests together.

Pointer capture belongs to the initiating device and pointer. Pen and eraser samples carry the supplied pressure, tilt, rotation, tangential pressure and buttons. The adapter combines fields belonging to one timestamp and window before dispatch. Only the initiating pointer can release a held contact. A host command can call `Scene::cancel_capture()` to cancel contacts while retaining keyboard focus. Handle `Cancel` and `Blur` to discard private edits. Text fields operate on UTF-8 code points, support composition preview and select-all replacement, and do not implement a rich text editor.

For a sortable list, call `scene.transfer_drag(viewport)` after the user starts a reorder. The viewport must be a visible, enabled ancestor with a group, panel or canvas event handler. On success it receives the remaining moves and the final release or cancellation with the original device and pointer. The item can scroll out of view. The handoff clears long-press detection and leaves keyboard focus unchanged. A failed handoff leaves the current capture intact.

On macOS, the window matches mouse presses and releases with their AppKit positions in the same event pump. A click without preceding motion uses its own location. SDL still supplies the pointer identity, button and click count. Events without a matching native position use the SDL coordinates.

On macOS the AppKit monitor owns pen input for its window. A second SDL report for the same press cannot capture a pointer. A pen contact that activates the application stays outside the scene through lift, even when the mouse button mask is clear. Activating with the keyboard leaves the next pen contact available. When a tablet reports a plain left release with no matching mouse press, the adapter can end the single outstanding pen contact at its last tablet position.

On iPadOS and Android, minimizing the window or entering the background clears pending pen samples and cancels captured contacts. A system picker can interrupt a gesture without sending a release. The next pen or touch contact starts a new gesture.

Wheel and precise pan events use the signed deltas delivered by AppKit. A host that receives modified wheel events should apply these deltas directly.

Set `Widget::context_menu` on an interactive row to receive `Input::Context` on a secondary click or a stationary touch. Pass that row's ID, the event's surface-local position, menu items and an action callback to `Scene::context_menu`. Keep a stable item identifier in each action. Closing the popup without a selection leaves the model unchanged.

Populate `MenuItem::children` for a branch. A child list opens beside the current column and can switch sides near a window edge. Moving back into an ancestor restores its selection and scroll offset. Use `Scene::set_popup_area(area, surface)` after resizing to keep lists and nested menus below system overlays. Each resize resets the allowed area to the viewport. Changing the area closes the open list on that surface.

For a colour-sensitive inspector, use a root `Kind::Modal` with `plain=true`. It captures input without dimming the artwork behind it. Close it on an outside press or `Input::Dismiss`. A press in another surface dismisses this kind of popover without starting an operation on the other surface.

### Select a value without opening a list

Set `Widget::flip_choices` on a `Kind::Dropdown`. A mouse wheel or trackpad pan that starts over the closed control changes its value. Once a panel scrolls, the rest of that gesture scrolls the panel even as controls move under the pointer. A pause of more than 280 ms starts a new gesture. A pen or finger can slide along either axis to preview a choice. Use `drag_threshold(device)` for panel gestures. Start dragging once movement from the press exceeds 5 logical points for a mouse, 7 for touch or 9 for a pen tip or eraser. Releasing commits a changed value with one `Input::Change`. Cancellation keeps the prior value. A tap still opens the list. Dragging inside the open list scrolls it.

`Widget::swatches` associates colors with item positions. A fully transparent swatch displays a diagonal mark. With `swatch_only`, the closed control hides the text. Keep item labels for the open list and accessibility. Call [`place_popover`](include/spiderui/floating.hpp) with an anchor, a desired size and a surface-local viewport to place a custom popup. It prefers the space below, can move above and shifts horizontally to stay within the surface.

Set `swatch_color_space` to tag the colored chips independently of the interface labels and outlines.

A canvas with `independent_touch` can take a finger before another canvas takes the pen. Use this for controls that must remain held while drawing. Keep the held widget's ID stable across layout changes and handle its release and cancellation independently of the pen. A canvas that takes over a captured press for scrubbing can call `Scene::claim_drag()` on press to disarm the pending scroll and long press. Existing active scrolls retain their owner.

### Switches and segmented controls

Keep one [Switch](include/spiderui/switch.hpp) per visible control. Call `configure(count, selected, style, reduced)` with a zero-based selection. `Style::Toggle` takes two values. `Style::Segments` gives each caption an equal share of the track. Pass the entire track bounds and the captured event to `input`. A drag previews a fractional position. On release or a keyboard change, apply the returned index and configure the switch with the accepted selection. Cancellation leaves the application value unchanged.

Use `paint` for the track and thumb, then draw the captions or icons. A null optics pointer selects a flat thumb. While `moving()` is true, call `advance(now)` with monotonic time and invalidate the widget whenever the method reports a change. The thumb widens and grows while held, then contracts on release. A tap between refreshes still produces a brief pulse. Reduced motion suppresses this animation.

### Tablet input

[Tablet discovery](include/spiderui/tablet.hpp) returns a snapshot of available model names, vendor and product IDs, and driver details where reported. Call `spiderui::connected_tablets()` outside input dispatch and refresh the list when the device picker is open. Compare `TabletModel` values instead of list positions. A platform may expose a pen only through its events. An empty device list is valid.

`Event::pen_vendor` and `pen_product` can be zero. AppKit’s `pen_tablet` value is vendor-defined. Do not assume it is a product ID. `pen_rotation` indicates a reported axis and distinguishes a reported zero angle from unavailable data. An eraser contact retains its device type through release. Handle plain barrel buttons independently from a reported eraser tip. `input_age_ms` measures the time from the native event timestamp to dispatch when available. It excludes work before the platform created the event.

Mobile SDL adapters can send a count before each batch of pen points. Sum `Event::pen_samples` and `pen_batches` over the contact to separate the sample rate from the callback rate. These counts include samples that left all reported axes unchanged. A zero on an individual event can mean that the previous event already carried the count. A backend without batch metadata leaves both totals at zero.

For a pen tip or eraser, read `Event::clicks` on the widget’s down and up events. When the host supplies no click count, the scene recognizes two taps from the same pointer on the same widget and surface. The first tap may drift by 9 logical units over 400 ms. The second press must begin within 13 units of the first press and within 450 ms of release. Hover motion between taps does not count as a drag. Cancellation and focus loss clear the pending tap.

### Restore a main window

Include [placement.hpp](include/spiderui/placement.hpp) and call `run(options, callbacks, placement)` with a `WindowPlacement` owned by the caller. Pass a default value on the first launch. After a normal return, save the value if `valid()` is true. An application that owns multiple profiles can store a separate placement per profile.

The host records the windowed client rectangle, monitor work area, content scale and maximised state. The rectangle uses [SDL window coordinates](https://wiki.libsdl.org/SDL3/README-highdpi). The host fits a displaced window to the available work area and keeps the last ordinary rectangle through full screen and minimisation. Wayland controls the position. Hidden windows and UIKit leave the supplied record untouched.

On macOS, the host preserves the requested client area when attaching the title toolbar. If the drawable size changes before the next resize event, the host lays out the frame against the acquired Metal texture before presenting it.

Set `WindowOptions::client_frame` on the desktop to paint artwork across the whole window. The first 36 points hold the centred title and window buttons. On macOS, AppKit shapes the four corners and window shadow. A transparent title area lets the scene fill the frame and receive pointer events across the top. The host hides the native title and buttons and restores the full-size content view when leaving full screen. Lay out interactive panels inside `Window::safe_area()` and paint the backdrop across the viewport. The whole glass title uses white type in the dark theme and black type in the light theme. Moving the artwork keeps the text color stable. The buttons remain visible at the upper left on macOS and the upper right elsewhere, including in full screen.

Drag anywhere along the title row outside the buttons and resize edges to move the window. Double-click there to maximise or restore it. Green toggles full screen. Hold Option on macOS or Alt elsewhere while clicking green to maximise or restore. Windows places green, yellow and red from left to right. Close calls `Callbacks::close_requested`. The host requests native borders if the platform cannot install the hit test.

Hosts that draw their own overlay after the scene can pass its sampling rectangle as the fourth argument to `Scene::paint`. Damage that touches the rectangle repaints the entire backdrop of that overlay. Unrelated damage stays local.

After a move, resize or monitor change, the host keeps the title and buttons within the available desktop. On Wayland the compositor handles movement. To enable double-click on Wayland, the SDL adapter must also send `SDL_EVENT_WINDOW_HIT_TEST` with the coordinates of each drag press in `data1` and `data2`.

Supply `Callbacks::live_resize` to reflow the scene while the native sizing loop owns the event pump. The host can call it after `layout` inside a poll. Keep it limited to layout and painting. On UIKit, `Window::hold_rotation_frame(true)` holds the preceding view at its original scale during a rotation. The application still chooses the document transform.

### Separate windows

`Window::panel_windows` accepts the complete set of native panels. Give each panel a unique nonzero ID. Set the root widget's `surface` to that ID and place its children in local coordinates. The main window uses ID 0. Route clicks with `Scene::hit(point, surface)` and obtain the backing pixels per point from `Window::surface_scale`. For a drag between windows, `panel_scale` gives the ratio between local points and main desktop units. Keep the panel's saved origin independent of its local size.

`Callbacks::prepare_panel_frame` runs on the window thread and reports the first frame and subsequent monitor changes. For device RGB output, query `surface_profile`, convert the colors, and call `set_surface_profile` with the same ICC data. The default is sRGB. A host may tag a transformed image with its source identifier for conversion in the callback. `panel_presented` reports a successful submission on that panel. Change the window list outside both callbacks.

| Desktop | Placement and presentation |
| --- | --- |
| macOS | AppKit supplies a backdrop under an alpha Metal layer. The frost setting blends the system material with clear glass. The system selects its blur kernel. Each screen supplies its backing scale and profile. |
| Windows | The Vulkan path renders alpha panels off screen. The window thread publishes premultiplied pixels to a layered window. Desktop effects depend on the compositor. |
| X11 | An active compositing manager, an ARGB visual and support for X11 and Xext at build time enable transparent windows. The host can use opaque panels otherwise. |
| Wayland | The compositor places native windows. Set `Widget::system_drag_handle` on a title region to initiate a compositor drag. A Vulkan device without direct presentation on this surface can copy its final image to the window. This path incurs a GPU readback. |

For a visible window check, build `spiderui_presentation` with tests enabled and run `spiderui_presentation panel` from the build directory. It opens a main window and a resizable auxiliary window. Both close after submitting frames. Use an isolated desktop for unattended checks.

## Docking, native events and localization

[DockLayout](include/spiderui/dock.hpp) owns split nodes, tab stacks and floating roots in back-to-front order. The host assigns a unique view ID for each instance and can attach several views to the same model. Use `dock` to insert or move a view, `float_view` to detach it and `arrange` to calculate hit areas from the current bounds. The document leaf stays in the main tree. Constrained geometry leaves the saved ratios intact. Store `state()` with the host's view settings and use `restore` to validate a replacement tree before applying it.

[FloatingLayout](include/spiderui/floating.hpp) keeps the saved placement, temporary displacement and attachment graph separate. Use `arrange(viewport, windows, gap)` to position a group of floating panels and buttons. List fixed edge strips first, followed by free `DockEdge::Tab` windows in front-to-back order. Put a newly expanded window ahead of its peers. Later items avoid the rectangles already placed. The result contains the resting bounds. Some overlap can remain if the viewport runs out of room. Use `avoid` to move just one view.

Start each layout from the saved rectangles. While `moving(id)` is true, call `advance(id, seconds)` with elapsed time and translate the original rectangle by its return value. Removing an obstacle lets the view return to its original anchor. Passing an already translated rectangle as the next home would cause drift.

Use `drop` with a list of candidate sites or `reparent` with a specific parent ID. A parent of zero detaches the view. An actual change returns `ParentChange`, which the host can use to switch content. An attempt to introduce a cycle fails before changing the graph. Call `forget` when removing the view.

Touch movement can scroll within a panel or its open dropdown. `Scene::on_touch_gesture` receives the starting and current contacts. The host can consume a motion to suppress the tap. A pen contact takes priority when `prefer_pen` is enabled. On iPad, the window bridges Pencil tap and squeeze, the system document picker, safe bounds, accessibility actions and background notifications. The macOS host exposes application menu commands and display profile data. Menu shortcut text is a label. The application's key callback resolves input.

Use `TouchGesture::surface` to interpret both sets of contacts in their originating window. In `Callbacks::drop_at`, inspect `DroppedFile::phase`. Use `Hover` to place an insertion preview, `Leave` to clear it and `File` to accept the path. A batch delivers `count` items in source order with a zero-based `index`. A single-file target can reject the entire batch before reading it. UIKit sets `accepted_at` when the user releases a drag, so a popover can ignore files delivered after it was replaced. An empty path indicates an unavailable item.

`Window::open_files` returns a selection of files. On UIKit, pass `false` as the second argument of `Window::open_photos` to limit the picker to one image. An empty selection means cancellation. Keep each temporary token for the full asynchronous read and copy the data before saving a persistent reference. UIKit routes hardware and software keyboard input through a native text field attached to the window.

[Catalog](include/spiderui/catalog.hpp) reads and writes a standard MessagePack map of UTF-8 strings. Duplicate keys, invalid text and trailing bytes are errors. Each catalog owns immutable bytes, a table of borrowed string views and a lookup index. A copy shares storage. Keep a catalog alive while using views returned by `find` or `entries`.

```cpp
#include <spiderui/catalog.hpp>

void begin_loading(spiderui::Translations& text) {
    text.fallback("en");
    text.load("en", "locales/en.msgpack");
    text.load("ja", "locales/ja.msgpack");
    text.select("ja");
}
```

Keep the service on the UI thread. File reads, validation and indexing run on background threads. In the idle callback, call `poll()` and update widget labels if it reports a change. The active table remains usable while the requested locale loads. `text(key)` returns an owned copy using the active table, fallback table or key. Inspect `failures()` for rejected files. Switching between installed languages uses `select` without another file read.

With tests enabled, build `spiderui_catalog_bench` and pass it a scratch directory. The benchmark writes five sample catalogs there and reports encoding, decoding with indexing, loading from disk and language selection separately. Each sample has 1,048,576 bytes of text values in addition to its keys and MessagePack headers. The combined measurement adds the encode and decode times from the same round. On systems with a thread CPU clock, compare those times with the CPU time for each stage. File reads and language selection have separate measurements.

## Painting and glass

```cpp
#include <spiderui/ui.hpp>

void refresh_region(spiderui::Scene& scene, spiderui::Id canvas) {
    scene.invalidate(canvas, {12, 16, 84, 32});
}
```

`Scene::paint` expands damage to device pixels. The renderer updates the affected rectangles of a retained color target and blits it into the acquired swapchain. A glass pane also depends on the backdrop within its sampling footprint. Damage propagates to affected panes in paint order. A new target, changed scale or cancelled GPU submission requires a complete repaint. Treat an uploaded `Picture` as immutable. Publish a fresh picture for a new image or draw a separate changed region.

Use `Scene::set_glass_tint` to set the panel color and opacity. Pass `std::nullopt` to return to the scene theme. `Painter::paper` draws a curved sheet with a fold position, bend radius and skew measured relative to its height. Use `PaperFace::Front` for the face, `Through` for a layer visible through it and `Back` for the reverse.

### Nested glass and text

Use the scene tint for the outer pane. The control tint has a separate opacity so a switch stays legible when the panel is nearly transparent. The controls share the backdrop and the same damage propagation rules as the pane.

```cpp
#include <spiderui/ui.hpp>

void set_material(spiderui::Scene& scene) {
    spiderui::Glass optics;
    optics.control_blur = 2.5f;
    optics.control_opacity = .48f;
    scene.set_glass(optics);
    scene.set_glass_tint(spiderui::Color::rgb(0x202835, .31f));
}
```

Set `Widget::control_glass` on a panel or use `Painter::control` in a custom painter. `Painter::capsule` uses the outer material. Without a scene tint these calls draw the supplied fallback fill. The secondary surface adds `control_blur` points to `frost`. The accepted ranges are 0–24 points and 0–1 opacity. For a fill with alpha `a` and control opacity `p` the result has alpha `a*p`. A colored selection uses the caller's RGB with alpha `a*(p + 0.8*(1-p))`. This keeps the accent recognizable through the same blur.

For labels and buttons that match the window title, set `Widget::monochrome_ink`. The scene resolves `caption_ink(theme)` at paint time and keeps the enabled or disabled opacity. This setting takes precedence over `adaptive_ink`.

For a caption that should follow local image brightness, use `Painter::contrast_text`. Use `contrast_ink` for an icon. The painter shapes the whole line and finds ink spans separated by empty columns. Each span samples 25 positions on the preceding boxes, glass and host images. The painter compares the contrast of black and white against the local mean, then clips the original shaped line to runs of the same color. Joined glyphs stay together. A variable backdrop or a GPU-only input adds a one-pixel contrasting edge. The estimate avoids a GPU readback and can differ from the final refracted image. The cache retains at most 96 sets of spans per thread. Text over 1536 bytes uses one color for the line.

### Compute an image on the display device

```text
host RGBA8 pictures ─┬─ source ─┐
                    ├─ base ───┼─ ImageStep → scratch slots → last step → Picture
                    └─ mask ───┘                                  ├─ image draw
                                                                └─ glass sampling
```

`Image(ImagePlan)` takes ownership of the input pictures, uniforms and fallback. The host keeps each `ImageKernel` and its compiled code alive for the entire lifetime of the plan and any submissions that reference it. Use kernels built into the application. The data file may specify values for those kernels. Never load executable code from an image.

```cpp
#include <spiderui/ui.hpp>
#include <utility>

spiderui::Picture one_pass(spiderui::Picture source,
                            const spiderui::ImageKernel& kernel,
                            std::vector<std::uint32_t> uniforms) {
    spiderui::ImagePlan plan;
    plan.inputs.push_back(std::move(source));
    plan.steps.push_back({&kernel, 0, 0, 0, 1, std::move(uniforms)});
    return std::make_shared<const spiderui::Image>(std::move(plan));
}
```

The example binds the same input to all three samplers. Use it with a kernel that ignores the base and mask. SDL GPU and Metal bind the samplers in source, base, mask order, a write-only RGBA8 target and one uniform block. Fill a multiple of four 32-bit words, between 4 and 1024. There are 12 slots including 1–11 immutable inputs of identical dimensions. Slot zero can hold a computed prefix whose own inputs are host images. Keep that picture across edits to reuse the device result. All other inputs must be host images. A step reads ready slots, takes its mask from the inputs and writes a different scratch slot. Reuse a scratch slot after its final read. The plan permits 1–1024 steps. The constructor throws `std::invalid_argument` on incompatible inputs or invalid slot use.

The renderer retains the last output as a device texture. Its host `rgba` array stays empty. Publish another immutable picture when a parameter changes. If the backend cannot create a kernel, it calls `ImagePlan::fallback` on the submission thread to fill the complete RGBA8 span, or reports an error if the callback is absent. Capture owned data in this callback. `Offscreen::submit` queues a frame, `wait_idle` waits for completion, and `render` also reads the pixels back. Include the wait when measuring individual frame latency.

### Color and optics

For a display transform on an image or multiply draw, set `Draw::color_cube` to an immutable RGBA8 atlas. Lay out N blue slices in rows of eight squares. Red runs across each square and green runs down. The atlas width is `8*N` and the height is `N*ceil(N/8)`, with N at least two. The renderer interpolates RGB in three dimensions and takes alpha from the source. Use a new atlas when the transform changes. Rebuild consumers and shaders together when the layouts of `Contour`, `Draw`, `Widget`, `Callbacks`, `TouchGesture` or `DroppedFile` change.

Set `Glass::tension` between 0 for a circular fillet and 1 for a raised meniscus. The CPU traces orthographic rays through the curved rim and the flat exit face. It stores offsets and energy by depth in `OpticalProfile`. The first row contains red, green and blue offsets plus irradiance. Additional rows each pack up to four other offsets. Use `rows` and `columns()` for the texture dimensions. A rim reflection approximates total internal reflection. See [Snell's law and dielectric Fresnel reflectance](https://www.pbr-book.org/4ed/Reflection_Models/Specular_Reflection_and_Transmission).

`Glass::samples` controls spatial sampling along the edge normal. Independently, `Glass::wavelengths` selects 3 (default), 5 or 15 bands for daylight integration. The fragment shader weights the component common to all three channels with D65 in linear RGB and samples the residual color along the corresponding channel rays. CIELCh hue and chroma modulate the dispersion offsets. More bands refine the colored fringes at high-contrast edges at the cost of extra samples. The [weight generator](tools/daylight.py) uses the [CIE D65](https://www.cie.co.at/datatable/cie-standard-illuminant-d65) and [CIE 1931 2° standard observer](https://cie.co.at/datatable/cie-1931-colour-matching-functions-2-degree-observer) tables.

When an affine, linearly sampled image covers the lens above a uniform background, the renderer maps refracted coordinates back into the source. A flat paper shadow can be part of this background. For a large image, the frost filter works on the source texels under each lens, including neighboring samples required by the blur. A margin lets small pans reuse the result. Extra regions can be filtered on demand when the cache fills. Intervening artwork, a clipped source or a filter footprint larger than the output surface uses an ordered capture of the composited backdrop. The renderer samples rasterized vector content. Detail is limited by the source resolution.

Use `droplet` and `Painter::glass_shape` for a rounded contour attached to a wall or corner. `Painter::glass_circles` merges nearby circles with a smooth boundary. A widget can use the same contour for hit testing. The host controls center, radius, adhesion, curvature and transition time. `Painter::pixel_bounds` keeps small nonempty rectangles visible at the current scale.

### Let a drop spread against a wall

Set `Contour::contact` on a single cap with nonempty `walls`. In this example the drop joins the top edge and an obstacle presses on its right. Use the same contour for `Painter::glass_shape` and `Contour::contains`. Give the widget `bounds()` so that its hit area includes the tapered ends.

```cpp
#include <spiderui/ui.hpp>

spiderui::Contour contact_shape() {
    auto c = spiderui::droplet({150, 42}, 36, {0, 0, 320, 220}, {0, -20}, 0);
    c.contact = spiderui::LiquidContact{{0, 38}, {.2f, 0}};
    return c;
}
```

The first pair sets the spread in points along the nearest vertical and horizontal walls. Set both values to let a drop join a corner. The compression vector points toward the obstacle. Its length is the fraction squeezed, from 0 to 0.5. The sides expand as the contact face flattens. The host can animate this vector back to zero without changing the saved radius. The [motion control proposal](docs/design/control-system.md) describes an approach to driving such properties.

For a curved slider, call `arc_band(center, radius, start, sweep, width)`. Angles are in radians. Positive angles run clockwise from the positive X axis. A zero sweep draws one round cap. A full turn produces a ring. Use the returned contour with `Painter::shape`, `Painter::glass_shape` or `Contour::contains`. A single contour holds either an arc or a group of circles.

On macOS, set `WindowOptions::center_title` to opt into a centered document title. The window name stays available to the system. The [native toolbar](https://developer.apple.com/documentation/appkit/nstoolbar/centereditemidentifiers) is removed for borderless views. `Callbacks::claims_shortcut` tells AppKit which printable Command chords the application owns on its focused SDL window. The query must have no side effects. Return false for unbound chords and use `Callbacks::key` for dispatch. Native text entry keeps platform handling.

On macOS and UIKit, `WindowOptions::low_latency` uses a Metal submission thread and a separate thread to acquire drawables. During pen contact, the encoder can update the retained target while waiting for a drawable. It copies the latest image when a drawable arrives. Set `Frame::on_submit` in `Callbacks::prepare_frame` to time submission of the main scene. Use thread-safe state and keep the callback short. Submission can precede presentation by a display interval or more.

Recompile the application and all libraries that exchange spiderUI objects against the same headers. The public window interface and the layouts of events, widgets and frames must agree across that boundary.

Input remains on the window thread. `Window::waker` returns a token for scheduling another idle callback from a worker. Stop jobs using the video subsystem in `Window::on_shutdown` before its resources are released. The handler also runs on an error exit. It must return without waiting for more events. On iPad, `suppress_metal_hud` applies to the application's Metal layer.

`Window::set_vsync(false)` requests immediate presentation. Check its return value and `Window::vsync()` when the platform only supports synchronized presentation. `Offscreen` uses the same GPU path and still needs a working video driver. Reading back an image waits for the GPU fence. The gallery accepts `--capture path.ppm` to render one frame in a hidden window.

With tests enabled, build `spiderui_compositor_bench`. Run `spiderui_compositor_bench 320 1 native 3` for native Metal on macOS. On a Vulkan machine, use `default` or `low-power` for the third argument. Arguments select the number of measured frames, pixel scale (1 or 2), backend preference and daylight band count. Append `passes` to compare individual effects and to pan a 3840 × 2160 drawing with and without eight frosted panels.

Normal submissions let CPU work continue while the GPU runs. For per-frame measurements the benchmark waits after every submission. On an SDL GPU backend, pass `queued` as the fifth argument to drain the queue after four submissions. The resulting `Group/frm` measures average time per frame in each group. Use the serialized run for individual frame latency. `Scene` measures display list generation, `Submit` measures submission on the caller and `Complete` includes both and the wait. Only native Metal reports a separate GPU execution time.

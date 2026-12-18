#include "desktop_overlay.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>
#elif defined(SPIDERUI_X11)
#include <X11/Xlib.h>
#include <X11/extensions/shape.h>
#endif

namespace spiderui::detail {
#if defined(SPIDERUI_X11)
void theme_window(SDL_Window* window, Theme theme) {
    auto props = SDL_GetWindowProperties(window);
    auto* display = static_cast<Display*>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr));
    const auto handle = static_cast<::Window>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    if (!display || !handle) return;
    const auto property = XInternAtom(display, "_GTK_THEME_VARIANT", False);
    const auto utf8 = XInternAtom(display, "UTF8_STRING", False);
    const std::string_view value = theme == Theme::Dark ? "dark" : "light";
    XChangeProperty(display, handle, property, utf8, 8, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(value.data()), int(value.size()));
    XFlush(display);
}
#elif !defined(_WIN32) && !defined(SPIDERUI_COCOA)
void theme_window(SDL_Window*, Theme) {}
#endif
#ifdef _WIN32
namespace {
HWND native(SDL_Window* window) {
    return static_cast<HWND>(
        SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
}
} // namespace
void theme_window(SDL_Window* window, Theme theme) {
    const auto hwnd = native(window);
    if (!hwnd) return;
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    const bool system_colors = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0)
                               && (contrast.dwFlags & HCF_HIGHCONTRASTON);
    const BOOL dark = !system_colors && theme == Theme::Dark;
    const auto colors = palette(theme);
    auto native_color = [system_colors](Color c) -> COLORREF {
        if (system_colors) return 0xffffffffu; // DWMWA_COLOR_DEFAULT
        return RGB(std::lround(c.r*255),std::lround(c.g*255),std::lround(c.b*255));
    };
    const auto background = native_color(colors.background);
    const auto ink = native_color(colors.ink);
    // SDKs predating Windows 11 omit these attributes. DWM ignores unsupported
    // ones, leaving the native light/dark caption on earlier systems.
    constexpr DWORD immersive_dark = 20, border_color = 34, caption_color = 35, text_color = 36;
    DwmSetWindowAttribute(hwnd, immersive_dark, &dark, sizeof(dark));
    DwmSetWindowAttribute(hwnd, border_color, &background, sizeof(background));
    DwmSetWindowAttribute(hwnd, caption_color, &background, sizeof(background));
    DwmSetWindowAttribute(hwnd, text_color, &ink, sizeof(ink));
}
// DWMSBT_TRANSIENTWINDOW is available from Windows 11 22H2. Earlier DWM
// versions keep the alpha surface supplied by SDL.
void panel_backdrop(SDL_Window* window, bool enabled, Theme theme) {
    auto hwnd = native(window);
    if (!hwnd)
        return;
    BOOL dark = theme == Theme::Dark;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    const int type = enabled ? 3 : 1;
    DwmSetWindowAttribute(hwnd, 38, &type, sizeof(type));
    MARGINS edges{enabled ? -1 : 0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(hwnd, &edges);
}

struct DesktopOverlay::State {
    HWND hint{};
    int width{}, height{}, line{};
    ~State() {
        if (hint)
            DestroyWindow(hint);
    }
    void move(SDL_Window* parent, int x, int y, int w, int h, int stroke) {
        HWND owner = native(parent);
        POINT origin{x, y};
        if (!owner || !ClientToScreen(owner, &origin))
            return;
        if (!hint) {
            hint = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                                   L"STATIC",
                                   L"",
                                   WS_POPUP,
                                   0,
                                   0,
                                   0,
                                   0,
                                   owner,
                                   nullptr,
                                   GetModuleHandleW(nullptr),
                                   nullptr);
            if (!hint)
                return;
        }
        if (width != w || height != h || line != stroke) {
            BITMAPINFO info{};
            auto& fields = info.bmiHeader;
            fields.biSize = sizeof(fields);
            fields.biWidth = w;
            fields.biHeight = -h;
            fields.biPlanes = 1;
            fields.biBitCount = 32;
            fields.biCompression = BI_RGB;
            void* bytes{};
            auto dc = CreateCompatibleDC(nullptr);
            if (!dc)
                return;
            auto pixels = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bytes, nullptr, 0);
            if (pixels && bytes) {
                auto old = SelectObject(dc, pixels);
                // Premultiplied BGRA, tint over the destination and a solid
                // border even at the very narrow tab insertion mark.
                for (int row = 0; row < h; ++row) {
                    auto dst = static_cast<std::uint32_t*>(bytes) + std::size_t(row) * w;
                    if (row < stroke || row >= h - stroke || w <= stroke * 2)
                        std::fill_n(dst, w, 0xff609bfaU);
                    else {
                        std::fill_n(dst, stroke, 0xff609bfaU);
                        std::fill_n(dst + stroke, w - stroke * 2, 0x30121d2fU);
                        std::fill_n(dst + w - stroke, stroke, 0xff609bfaU);
                    }
                }
                BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                SIZE size{w, h};
                POINT zero{};
                if (UpdateLayeredWindow(hint, nullptr, &origin, &size, dc, &zero, 0, &blend, ULW_ALPHA)) {
                    width = w;
                    height = h;
                    line = stroke;
                }
                SelectObject(dc, old);
            }
            if (pixels)
                DeleteObject(pixels);
            DeleteDC(dc);
        }
        SetWindowPos(hint,
                     HWND_TOPMOST,
                     origin.x,
                     origin.y,
                     0,
                     0,
                     SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
    }
};
#elif defined(SPIDERUI_X11)
struct DesktopOverlay::State {
    Display* display{};
    ::Window hint{};
    ~State() {
        if (hint) {
            XDestroyWindow(display, hint);
            XFlush(display);
        }
    }
    void move(SDL_Window* parent, int x, int y, int w, int h, int stroke) {
        auto props = SDL_GetWindowProperties(parent);
        display =
            static_cast<Display*>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr));
        auto source = static_cast<::Window>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
        if (!display || !source)
            return;
        const auto root = DefaultRootWindow(display);
        ::Window child{};
        int left{}, top{};
        if (!XTranslateCoordinates(display, source, root, x, y, &left, &top, &child))
            return;
        if (!hint) {
            int major{}, minor{}, event{}, error{};
            if (!XShapeQueryExtension(display, &event, &error) || !XShapeQueryVersion(display, &major, &minor) ||
                (major == 1 && minor < 1))
                return;
            XSetWindowAttributes a{};
            a.override_redirect = True;
            a.background_pixel = 0x609bfa;
            hint = XCreateWindow(display,
                                 root,
                                 left,
                                 top,
                                 w,
                                 h,
                                 0,
                                 CopyFromParent,
                                 InputOutput,
                                 CopyFromParent,
                                 CWOverrideRedirect | CWBackPixel,
                                 &a);
            XShapeCombineRectangles(display, hint, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);
        }
        XMoveResizeWindow(display, hint, left, top, w, h);
        const auto W = static_cast<unsigned short>(w), H = static_cast<unsigned short>(h);
        const auto s = static_cast<unsigned short>(std::min({w, h, stroke}));
        XRectangle rects[] = {{0, 0, W, s}, {0, short(h - s), W, s}, {0, 0, s, H}, {short(w - s), 0, s, H}};
        XShapeCombineRectangles(display, hint, ShapeBounding, 0, 0, rects, 4, ShapeSet, Unsorted);
        XMapRaised(display, hint);
        XFlush(display);
    }
};
#else
struct DesktopOverlay::State {
    void move(SDL_Window*, int, int, int, int, int) {}
};
#endif
DesktopOverlay::DesktopOverlay() = default;
DesktopOverlay::~DesktopOverlay() = default;
void DesktopOverlay::show(SDL_Window* owner, Rect r, float units) {
    if (r.empty() || units <= 0 || !std::isfinite((r.x + r.y + r.w + r.h) / units)) {
        state_.reset();
        return;
    }
    if (!state_)
        state_ = std::make_unique<State>();
    const auto native_pt = [&](float v) { return int(std::lround(v / units)); };
    state_->move(owner,
                 native_pt(r.x),
                 native_pt(r.y),
                 std::max(1, native_pt(r.w)),
                 std::max(1, native_pt(r.h)),
                 std::max(1, native_pt(2)));
}
} // namespace spiderui::detail

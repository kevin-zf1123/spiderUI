#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "../src/desktop_overlay.hpp"
#include "../src/panel_window.hpp"
#include <windows.h>
#include <iostream>
#include <stdexcept>
namespace {
void require(bool ok, const char* name) {
    if (!ok)
        throw std::runtime_error(name);
}
struct Owned {
    HWND parent{};
    HWND hint{};
};
BOOL CALLBACK find_hint(HWND w, LPARAM param) {
    auto& pair = *reinterpret_cast<Owned*>(param);
    if (GetWindow(w, GW_OWNER) == pair.parent && (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_LAYERED)) {
        pair.hint = w;
        return FALSE;
    }
    return TRUE;
}
} // namespace
int main() {
    using namespace spiderui;
    try {
        detail::Video video;
        std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> parent(
            SDL_CreateWindow("panel test", 240, 170, SDL_WINDOW_HIDDEN), SDL_DestroyWindow);
        require(bool(parent), "create owner");
        auto hwnd = static_cast<HWND>(SDL_GetPointerProperty(
            SDL_GetWindowProperties(parent.get()), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
        require(hwnd != nullptr, "native handle");
        detail::DesktopOverlay drag;
        auto* active = GetActiveWindow();
        auto show = [&](Rect area, float unit) {
            drag.show(parent.get(), area, unit);
            Owned pair{hwnd, {}};
            EnumThreadWindows(GetCurrentThreadId(), find_hint, reinterpret_cast<LPARAM>(&pair));
            require(pair.hint != nullptr, "missing owned overlay");
            constexpr LONG_PTR expected = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
            require((GetWindowLongPtrW(pair.hint, GWL_EXSTYLE) & expected) == expected &&
                        GetActiveWindow() == active,
                    "overlay took input");
            RECT b{};
            POINT p{LONG(area.x / unit), LONG(area.y / unit)};
            require(ClientToScreen(hwnd, &p) && GetWindowRect(pair.hint, &b) && b.left == p.x && b.top == p.y &&
                        b.right - b.left == area.w / unit && b.bottom - b.top == area.h / unit,
                    "native bounds do not match client preview");
            return pair.hint;
        };
        auto first = show({-20, 23, 88, 48}, 1);
        require(show({300, -67, 88, 48}, 1) == first, "moving should reuse preview");
        show({-48, -40, 4, 84}, .5f);
        drag.show(parent.get(), {}, 1.f);
        require(!IsWindow(first), "preview remained after drop");
        // Run a transparent Vulkan surface through the same renderer used by
        // detached production panels, not just the window used as a drag hint.
        PanelWindow spec{50, {22, 22, 191, 130}, "translucent panel", true};
        detail::PanelSurface surface(parent.get(), Backend::Vulkan, spec, 1.f, false, [] {});
        require(surface.window() && (SDL_GetWindowFlags(surface.window()) & SDL_WINDOW_TRANSPARENT),
                "missing alpha-capable panel");
        WindowOptions options;
        options.hidden = true;
        options.backend = Backend::Vulkan;
        Callbacks callbacks;
        unsigned publications = 0;
        callbacks.panel_presented = [&](Window&, Id id) {
            require(id == spec.id, "unexpected publication surface");
            ++publications;
        };
        callbacks.start = [&](Window& window) {
            auto& scene = window.scene();
            scene.resize(191, 130, spec.id);
            Widget pane{55, 0, Kind::Panel, {0, 0, 191, 130}};
            pane.translucent = true;
            pane.surface = spec.id;
            pane.radius = 16;
            scene.put(pane);
            auto present = [&] {
                auto deadline = SDL_GetTicks() + 10000;
                do {
                    surface.draw(window, callbacks);
                    if (!scene.dirty(spec.id) && !surface.presenting_layer())
                        return;
                    SDL_Delay(1);
                } while (SDL_GetTicks() < deadline);
                throw std::runtime_error("panel submission stalled");
            };
            present();
            auto child = static_cast<HWND>(SDL_GetPointerProperty(
                SDL_GetWindowProperties(surface.window()), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
            require(child && (GetWindowLongPtrW(child, GWL_EXSTYLE) & WS_EX_LAYERED),
                    "panel lost compositor alpha");
            require(!scene.dirty(spec.id), "detached panel did not submit its image");
            spec.bounds = {69, 49, 287, 174};
            surface.update(spec, 1.f);
            scene.resize(287, 174, spec.id);
            pane.bounds = {0, 0, 287, 174};
            scene.put(pane);
            present();
            require(!scene.dirty(spec.id), "resized panel did not complete presentation");
            require(publications == 2, "missing initial or resized panel callback");
            window.close();
        };
        require(run(options, callbacks) == 0, "host loop failed");
        std::cout
            << "native overlay offset, secondary display coordinates, scale, no activation, dismissal passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}

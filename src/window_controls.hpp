#pragma once
#include <spiderui/ui.hpp>
#include <SDL3/SDL.h>

namespace spiderui::detail {
// The centre grip remains reachable while the corner controls are hidden.
class WindowControls {
public:
    enum class Part { Outside, Surround, Move, Close, Minimize, Zoom, Fullscreen, Grip };
    struct Response {
        bool changed{}, consumed{};
        Part activate{Part::Outside};
    };
    enum class Layout { Mac, Windows, Right };
    explicit WindowControls(Layout layout) : layout_(layout) {}
    Rect bounds(Rect view) const;
    static constexpr float grip_bottom = 24;
    static Rect grip(Rect view);
    Part hit(Rect view, Point at) const;
    bool compositor_press(Rect view, Point at, std::uint64_t time);
    SDL_HitTestResult edge(Rect view, Point at, bool zoomed) const;
    Response input(Rect view, const Event&, bool busy, bool fullscreen = false);
    void paint(Frame&, Theme, bool zoomed, bool fullscreen = false) const;
    bool visible() const { return over_ != Part::Outside || (held() && !gripping()); }
    bool held() const { return held_ != Part::Outside; }
    bool gripping() const { return held_ == Part::Grip; }

private:
    Layout layout_;
    Part at(int index) const;
    Part over_{Part::Outside}, held_{Part::Outside};
    bool option_{}, double_click_{};
    Point down_{}, compositor_down_{};
    std::uint64_t compositor_time_{};
    Device device_{};
    std::uint64_t pointer_{};
};
}  // namespace spiderui::detail

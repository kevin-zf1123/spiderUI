#pragma once
#include <spiderui/ui.hpp>
#include <SDL3/SDL.h>

namespace spiderui::detail {
// Client-side window decoration. It floats over a full-size scene and has
// no hit area until the pointer visits the outside edge of the corner.
class WindowControls {
public:
    enum class Part { Outside, Surround, Move, Close, Minimize, Zoom };
    struct Response {
        bool changed{}, consumed{};
        Part activate{Part::Outside};
    };
    explicit WindowControls(bool left) : left_(left) {}
    Rect bounds(Rect view) const;
    Part hit(Rect view, Point at) const;
    SDL_HitTestResult edge(Rect view, Point at, bool zoomed) const;
    Response input(Rect view, const Event&, bool busy);
    void paint(Frame&, Theme, bool zoomed) const;
    bool visible() const { return over_ != Part::Outside || held_ != Part::Outside; }
    bool held() const { return held_ != Part::Outside; }

private:
    bool left_;
    Part over_{Part::Outside}, held_{Part::Outside};
    Device device_{};
    std::uint64_t pointer_{};
};
}  // namespace spiderui::detail

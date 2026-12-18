#pragma once
#include "alpha_panel.hpp"
#include "internal.hpp"
#include <optional>
#include "pen.hpp"
#ifdef SPIDERUI_COCOA
#include "input_apple.hpp"
#include "present_apple.hpp"
#endif

namespace spiderui::detail {
// Surface lifetime is owned by the primary event pump. Each has its own
// swapchain and logical scale. All input still reaches the one Scene.
class PanelSurface {
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> handle_{nullptr, SDL_DestroyWindow};
    std::unique_ptr<AlphaPanel> alpha_;
    std::unique_ptr<Renderer> renderer_;
#ifdef SPIDERUI_COCOA
    std::unique_ptr<MetalPresenter> presenter_;
#endif
#ifdef _WIN32
    std::optional<std::pair<bool,Theme>> backdrop_;
#endif
    PanelWindow placed_;
    Scene* scene_{};
    bool managed_{};
    bool shown_{};
    float scale_{1};

public:
    PanelSurface(SDL_Window*, Backend, const PanelWindow&, float, bool, std::function<void()>);
    ~PanelSurface();
    SDL_Window* window() const { return handle_.get(); }
    bool presenting_layer() const { return alpha_ && alpha_->pending(); }
    float factor() const;
    void update(const PanelWindow&, float);
    void vsync(bool);
    void draw(Window&, const Callbacks&);
    bool monitor_changed{true};
#ifdef SPIDERUI_COCOA
    std::shared_ptr<AppleInput> input;
#endif
    PenPackets pens;
    WheelAnchor wheel;
};
} // namespace spiderui::detail

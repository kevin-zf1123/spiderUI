#pragma once
#include "internal.hpp"
namespace spiderui::detail {
bool compositor_positions();
bool copy_to_window(SDL_Window*,const Image&);
// The GPU back end doesn't own an alpha swapchain on every desktop.
// In this case render asynchronously and present the premultiplied image
// using the compositor's native surface on the window thread.
class AlphaPanel {
    struct State;
    std::unique_ptr<State> state_;

public:
    static bool supported(SDL_Window*);
    AlphaPanel(SDL_Window*, Backend, std::function<void()> wake);
    ~AlphaPanel();
    void submit(Frame);
    enum class Outcome { Empty, Busy, Published, Resized };
    Outcome present();
    bool pending() const;
};
} // namespace spiderui::detail

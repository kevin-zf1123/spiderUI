#pragma once
#include <spiderui/window.hpp>
#include <spiderui/text.hpp>
#include <SDL3/SDL.h>

namespace spiderui::detail {
inline Picture raster_text(std::string_view text, float pixel_size) {
    return rasterize_text(text, pixel_size);
}
[[noreturn]] void fail(std::string_view);
struct Video {
    Video() {
        // The host dispatches complete pen packets. Synthesized mouse/touch
        // events can split a pressure update away from its matching position.
        SDL_SetHint(SDL_HINT_PEN_MOUSE_EVENTS, "0");
        SDL_SetHint(SDL_HINT_PEN_TOUCH_EVENTS, "0");
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
            fail("Start video");
    }
    ~Video() { SDL_QuitSubSystem(SDL_INIT_VIDEO); }
    Video(const Video&) = delete;
    Video& operator=(const Video&) = delete;
};
class Renderer {
    struct State;
    std::unique_ptr<State> state_;

public:
    explicit Renderer(Backend, bool low_power=false);
    ~Renderer();
    SDL_GPUDevice* device() const;
    std::string_view driver() const;
    void pace_frames();
    bool ready() const;
    bool pending_display() const;
    bool retry_display(SDL_Window*);
    std::shared_ptr<Image> draw(const Frame&, float scale, SDL_Window* window, bool readback);
};
} // namespace spiderui::detail

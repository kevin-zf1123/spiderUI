#pragma once
#include "internal.hpp"
#include <optional>

namespace spiderui::detail {
// The frame is immutable once it leaves the window thread. Until it returns,
// all new invalidations stay in Scene; a pen burst cannot build a frame queue.
struct PresentedFrame {
    Frame frame;
    Picture capture;
    bool displayed{};
    double drawable_ms{},gpu_ms{};
};
class MetalPresenter {
public:
    virtual ~MetalPresenter() = default;
    virtual bool ready() const = 0;
    // Request a drawable asynchronously before snapshotting the scene.
    // On success report the acquired texture size. The native title bar
    // may have reduced the content view since SDL last measured the window.
    virtual bool prepare_drawable(int& width,int& height) = 0;
    virtual void submit(Frame, bool capture) = 0;
    virtual std::optional<PresentedFrame> poll() = 0;
    virtual void sync(bool) = 0;
};
std::unique_ptr<MetalPresenter> make_presenter(SDL_Window*, bool hidden, std::function<void()> wake);
} // namespace spiderui::detail

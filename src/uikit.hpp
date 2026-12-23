#pragma once
#include <spiderui/window.hpp>
#include <functional>
#include <memory>
#include <string>
struct SDL_Window;
namespace spiderui::detail {
void disable_metal_hud(SDL_Window*);
struct UIKitHost {
    virtual ~UIKitHost() = default;
    // Called by the window thread while a system editor owns text input.
    virtual bool edit(Scene&) = 0;
    virtual void hold_rotation_frame(bool) = 0;
    virtual bool rotating() const = 0;
    virtual void presented() = 0;
    virtual void accessibility(std::vector<AccessibleItem>) = 0;
    virtual void photos(PhotoSelection, bool multiple) = 0;
    virtual void pick(bool folder, bool multiple, PhotoSelection) = 0;
};
std::shared_ptr<UIKitHost> make_uikit(SDL_Window*, std::function<void(bool)> pencil, std::function<void(Id, int)>,
                                       std::function<void(DroppedFile)>);
} // namespace spiderui::detail

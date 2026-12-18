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
    virtual void accessibility(std::vector<AccessibleItem>) = 0;
    virtual void photos(PhotoSelection) = 0;
    virtual void pick(bool folder, std::function<void(std::string)>) = 0;
};
std::shared_ptr<UIKitHost> make_uikit(SDL_Window*, std::function<void(bool)> pencil, std::function<void(Id, int)>,
                                       std::function<void(DroppedFile)>);
} // namespace spiderui::detail

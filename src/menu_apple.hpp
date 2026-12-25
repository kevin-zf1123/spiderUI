#pragma once
#include <spiderui/window.hpp>
struct SDL_Window;
namespace spiderui::detail {
struct MenuBar {
    virtual ~MenuBar() = default;
    virtual void update(std::vector<MenuItem>) = 0;
};
struct WindowTitle {
    virtual ~WindowTitle() = default;
    virtual void show(bool) = 0;
    virtual void refresh() = 0;
};
void use_client_frame(SDL_Window*);
void maximize_if_needed(SDL_Window*);
std::shared_ptr<WindowTitle> center_title(SDL_Window*);
using ShortcutOwner = std::function<bool(Key, unsigned)>;
std::shared_ptr<MenuBar> make_menus(std::function<void(std::string)>, ShortcutOwner);
} // namespace spiderui::detail

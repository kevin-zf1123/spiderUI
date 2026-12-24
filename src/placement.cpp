#include "placement.hpp"
#include <algorithm>
#include <cmath>
#include <memory>

namespace spiderui {
namespace {
bool usable(Rect r) {
    return std::isfinite(r.x) && std::isfinite(r.y) && std::abs(r.x)<(1<<23) && std::abs(r.y)<(1<<23) &&
           r.w>=1 && r.h>=1 && r.w<=65536 && r.h<=65536;
}
bool scale_ok(float s) {return s>=.25f && s<=16.f;}
} // namespace
bool WindowPlacement::valid() const {
    return usable(bounds) && (!positioned || usable(work_area)) && scale_ok(content_scale) &&
           display.size()<=1024 && display.find('\0')==std::string::npos;
}
namespace detail {
Rect restore_bounds(const WindowPlacement& saved,std::span<const Monitor> monitors,Borders border) {
    if(!saved.valid())return {};
    if(monitors.empty() || !saved.positioned)return saved.bounds;
    const Monitor* chosen{};
    bool matched=false;
    double best=-1;
    for(const auto& m:monitors) {
        if(!usable(m.work) || !scale_ok(m.scale))continue;
        const bool same=!saved.display.empty() && m.name==saved.display;
        if(matched && !same)continue;
        const auto overlap=m.work.clipped(saved.work_area);
        const auto area=overlap.empty()?0.:double(overlap.w)*overlap.h;
        if(!chosen || (same && !matched) || area>best) {
            chosen=&m;
            best=area;
            matched=same;
        }
    }
    if(!chosen)return saved.bounds;
    const auto work=chosen->work;
    const auto ratio=chosen->scale/saved.content_scale;
    Rect b=saved.bounds;
    const auto old=saved.work_area;
    const float width=std::max(1.f,work.w-border.left-border.right);
    const float height=std::max(1.f,work.h-border.top-border.bottom);
    if (old == work && ratio == 1) {
        // Keep intentional spans on a multi-monitor desktop if both corners,
        // the full grab handle and the bottom controls remain reachable.
        const auto visible = [&](Rect area) {
            return std::ranges::any_of(monitors, [&](const Monitor& m) {
                return usable(m.work) && area.clipped(m.work) == area;
            });
        };
        const float top = std::min(b.h, 42.f), side = std::min(b.w, 118.f), grip = std::min(b.w, 176.f);
        if (b.w <= width && b.h <= height && monitors.size() > 1 &&
            visible({b.x, b.y, side, top}) && visible({b.x + b.w - side, b.y, side, top}) &&
            visible({b.x + (b.w - grip) / 2, b.y, grip, top}) &&
            visible({b.x, b.y + b.h - 1, 1, 1}) && visible({b.x + b.w - 1, b.y + b.h - 1, 1, 1}))
            return b;
        b.w = std::min(b.w, width);
        b.h = std::min(b.h, height);
        b.x = std::clamp(b.x, work.x + border.left, work.x + border.left + (width - b.w));
        b.y = std::clamp(b.y, work.y + border.top, work.y + border.top + (height - b.h));
        return b;
    }
    const auto axis=[](float at,float length,float start,float span,float next,float space,float size) {
        if(space<=size)return next;
        const float fraction=span>length?std::clamp((at-start)/(span-length),0.f,1.f):.5f;
        return next+std::round((space-size)*fraction);
    };
    b.w=std::clamp(std::round(b.w*ratio),1.f,width);
    b.h=std::clamp(std::round(b.h*ratio),1.f,height);
    b.x=axis(saved.bounds.x,saved.bounds.w,old.x+border.left,old.w-border.left-border.right,
             work.x+border.left,width,b.w);
    b.y=axis(saved.bounds.y,saved.bounds.h,old.y+border.top,old.h-border.top-border.bottom,
             work.y+border.top,height,b.h);
    return b;
}
namespace {
#ifndef SPIDERUI_UIKIT
bool desktop_positions() {
    const auto* driver=SDL_GetCurrentVideoDriver();
    return driver && std::string_view(driver)!="wayland";
}
Monitor monitor(SDL_DisplayID id) {
    Monitor out;
    SDL_Rect rect;
    if(!id || !SDL_GetDisplayUsableBounds(id,&rect))return out;
    out.work={float(rect.x),float(rect.y),float(rect.w),float(rect.h)};
    auto scale=SDL_GetDisplayContentScale(id);
    if(scale_ok(scale))out.scale=scale;
    if(auto name=SDL_GetDisplayName(id))out.name=name;
    return out;
}
std::vector<Monitor> monitors() {
    std::vector<Monitor> out;
    const auto primary=SDL_GetPrimaryDisplay();
    int count{};
    std::unique_ptr<SDL_DisplayID,decltype(&SDL_free)> list(SDL_GetDisplays(&count),SDL_free);
    for(int i=0;list && i<count;++i) {
        auto m=monitor(list.get()[i]);
        if(!usable(m.work))continue;
        if(list.get()[i]==primary)out.insert(out.begin(),std::move(m));
        else out.push_back(std::move(m));
    }
    return out;
}
#endif
} // namespace
SDL_Window* create_main_window(const WindowOptions& opts,const WindowPlacement* saved) {
    auto flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#if !defined(SPIDERUI_UIKIT) && !defined(__ANDROID__)
    if (opts.client_frame)
        flags |= SDL_WINDOW_BORDERLESS;
#endif
#ifndef SPIDERUI_UIKIT
    if(!opts.hidden && saved && saved->valid()) {
        const auto screens=monitors();
        const bool positioned=desktop_positions() && saved->positioned && !screens.empty();
        auto b=restore_bounds(*saved,screens);
        if(!positioned && !screens.empty()) {
            b.w=std::min(b.w,screens.front().work.w);
            b.h=std::min(b.h,screens.front().work.h);
        }
        // Start hidden so the desktop never presents an intermediate,
        // centred window. Use the destination screen to measure decorations.
        const auto props=SDL_CreateProperties();
        if(props) {
            SDL_SetStringProperty(props,SDL_PROP_WINDOW_CREATE_TITLE_STRING,opts.title.c_str());
            SDL_SetNumberProperty(props,SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER,int(b.w));
            SDL_SetNumberProperty(props,SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER,int(b.h));
            SDL_SetBooleanProperty(props,SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN,true);
            SDL_SetBooleanProperty(props,SDL_PROP_WINDOW_CREATE_BORDERLESS_BOOLEAN,(flags & SDL_WINDOW_BORDERLESS)!=0);
            SDL_SetBooleanProperty(props,SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN,true);
            SDL_SetBooleanProperty(props,SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN,true);
            if(positioned) {
                SDL_SetNumberProperty(props,SDL_PROP_WINDOW_CREATE_X_NUMBER,int(b.x));
                SDL_SetNumberProperty(props,SDL_PROP_WINDOW_CREATE_Y_NUMBER,int(b.y));
            }
            auto win=SDL_CreateWindowWithProperties(props);
            SDL_DestroyProperties(props);
            if(win) {
                Borders border;
                if(positioned && SDL_GetWindowBordersSize(win,&border.top,&border.left,&border.bottom,&border.right)) {
                    auto adjusted=restore_bounds(*saved,screens,border);
                    if(adjusted.w!=b.w || adjusted.h!=b.h)SDL_SetWindowSize(win,int(adjusted.w),int(adjusted.h));
                    if(adjusted.x!=b.x || adjusted.y!=b.y)SDL_SetWindowPosition(win,int(adjusted.x),int(adjusted.y));
                }
                if(SDL_ShowWindow(win)) {
#ifndef SPIDERUI_COCOA
                    if(saved->maximized)SDL_MaximizeWindow(win);
#endif
                    return win;
                }
                SDL_DestroyWindow(win);
            }
        }
        SDL_ClearError();
    }
#else
    (void)saved;
#endif
    return SDL_CreateWindow(opts.title.c_str(),opts.width,opts.height,flags|(opts.hidden?SDL_WINDOW_HIDDEN:0));
}
void protect_main_window(SDL_Window* win) {
#if !defined(SPIDERUI_UIKIT) && !defined(__ANDROID__)
    const auto flags = SDL_GetWindowFlags(win);
    if (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_HIDDEN))
        return;
    int w{}, h{}, x{}, y{};
    const auto display = monitor(SDL_GetDisplayForWindow(win));
    if (!usable(display.work) || !SDL_GetWindowSize(win, &w, &h) || w <= 0 || h <= 0)
        return;
    const bool positioned = desktop_positions() && SDL_GetWindowPosition(win, &x, &y);
    Borders border;
    SDL_GetWindowBordersSize(win, &border.top, &border.left, &border.bottom, &border.right);
    const Rect current{float(x), float(y), float(w), float(h)};
    const WindowPlacement placement{current, display.work, display.name, display.scale, true, false};
    auto target = restore_bounds(placement, monitors(), border);
    if (target.empty())
        return;
    if (target.w != w || target.h != h)
        SDL_SetWindowSize(win, int(target.w), int(target.h));
    if (positioned && (target.x != x || target.y != y))
        SDL_SetWindowPosition(win, int(target.x), int(target.y));
#else
    (void)win;
#endif
}
void remember_main_window(SDL_Window* win,WindowPlacement& saved) {
#ifndef SPIDERUI_UIKIT
    auto flags=SDL_GetWindowFlags(win);
    if(flags&(SDL_WINDOW_FULLSCREEN|SDL_WINDOW_MINIMIZED|SDL_WINDOW_HIDDEN))return;
    if(flags&SDL_WINDOW_MAXIMIZED) {
        saved.maximized=true;
        return;
    }
    int w{},h{},x{},y{};
    if(!SDL_GetWindowSize(win,&w,&h) || w<=0 || h<=0)return;
    WindowPlacement next;
    next.bounds={0,0,float(w),float(h)};
    if(desktop_positions()) {
        auto m=monitor(SDL_GetDisplayForWindow(win));
        if(!usable(m.work) || !SDL_GetWindowPosition(win,&x,&y))return;
        next.display=std::move(m.name);
        next.work_area=m.work;
        next.content_scale=m.scale;
        next.bounds.x=float(x);
        next.bounds.y=float(y);
        next.positioned=true;
    }
    if(next.valid())saved=std::move(next);
#else
    (void)win;
    (void)saved;
#endif
}
} // namespace detail
} // namespace spiderui

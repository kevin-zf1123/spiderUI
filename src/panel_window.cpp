#include "panel_window.hpp"
#include "desktop_overlay.hpp"
#ifdef SPIDERUI_COCOA
#include "input_apple.hpp"
#endif
#include <algorithm>
#include <cmath>
namespace spiderui::detail {
PanelSurface::PanelSurface(SDL_Window* parent,
                           Backend backend,
                           const PanelWindow& spec,
                           float factor,
                           bool sync,
                           std::function<void()> wake) {
    managed_=compositor_positions();
    auto b = spec.bounds;
    auto create = [&](SDL_WindowFlags extra) {
        handle_.reset(SDL_CreateWindow(spec.title.c_str(), int(std::ceil(b.w / factor)),
                                       int(std::ceil(b.h / factor)), SDL_WINDOW_BORDERLESS |
                                       SDL_WINDOW_UTILITY | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                       SDL_WINDOW_HIDDEN | extra));
    };
    create(SDL_WINDOW_TRANSPARENT);
    // SDL 3.4 rejects SDL_WINDOW_TRANSPARENT in the GPU claim itself.
    // Cocoa presents through a CAMetalLayer. Other compositors take the
    // output of an off-screen GPU pass, with opaque swapchains as fallback.
    bool native_alpha=false;
#ifdef SPIDERUI_COCOA
    native_alpha=backend!=Backend::Vulkan;
#endif
    if (!window() || (!native_alpha&&!AlphaPanel::supported(window())))
        create(0);
    if (!window())
        fail("Create panel window");
#ifdef _WIN32
    pens.observe(window());
#endif
#ifdef SPIDERUI_COCOA
    // A Cocoa child follows its parent's origin, even across displays.
    // Palette coordinates are global and must stay independent of that move.
    (void)parent;
#else
    if (!SDL_SetWindowParent(window(), parent))
        fail("Attach panel window");
#endif
    if(managed_) {
        SDL_SetWindowHitTest(window(),[](SDL_Window*,const SDL_Point* pt,void* userdata)->SDL_HitTestResult{
            auto& panel=*static_cast<PanelSurface*>(userdata);
            if(!panel.scene_)return SDL_HITTEST_NORMAL;
            try {
                auto factor=panel.factor();
                auto id=panel.scene_->hit({pt->x*factor,pt->y*factor},panel.placed_.id);
                if(id&&panel.scene_->get(id).system_drag_handle)return SDL_HITTEST_DRAGGABLE;
            } catch(...) { /* The panel may be closing while its layout changes. */ }
            return SDL_HITTEST_NORMAL;
        },this);
    }
    update(spec, factor);
#ifdef SPIDERUI_COCOA
    configure_panel(window());
    if (backend != Backend::Vulkan) {
        presenter_ = make_presenter(window(), false, std::move(wake));
        presenter_->sync(sync);
        return;
    }
#endif
    if (SDL_GetWindowFlags(window()) & SDL_WINDOW_TRANSPARENT) {
        alpha_ = std::make_unique<AlphaPanel>(window(),backend,std::move(wake));
        return;
    }
    renderer_ = std::make_unique<Renderer>(backend);
    if (!SDL_ClaimWindowForGPUDevice(renderer_->device(), window()))
        fail("Create panel swapchain");
    renderer_->pace_frames();
    vsync(sync);
}
PanelSurface::~PanelSurface() {
    if(managed_)SDL_SetWindowHitTest(window(),nullptr,nullptr);
#ifdef SPIDERUI_COCOA
    input.reset();
    presenter_.reset();
#endif
    if (renderer_)
        SDL_ReleaseWindowFromGPUDevice(renderer_->device(), window());
}
float PanelSurface::factor() const {
    const auto scale = SDL_GetWindowDisplayScale(window());
    return scale > 0 ? SDL_GetWindowPixelDensity(window()) / scale : 1;
}
void PanelSurface::update(const PanelWindow& spec, float desktop_factor) {
    if (spec.title != placed_.title)
        SDL_SetWindowTitle(window(), spec.title.c_str());
    const auto b = spec.bounds;
    int x{},y{};
    const int left=int(std::lround(b.x/desktop_factor)), top=int(std::lround(b.y/desktop_factor));
    if (!managed_&&(!SDL_GetWindowPosition(window(),&x,&y) || x!=left || y!=top))
        SDL_SetWindowPosition(window(),left,top);
    const auto f = factor();
    if (!placed_.id || b.w != placed_.bounds.w || b.h != placed_.bounds.h || f != scale_) {
        scale_ = f;
        SDL_SetWindowSize(window(), std::max(1, int(std::round(b.w / f))), std::max(1, int(std::round(b.h / f))));
    }
    placed_ = spec;
}
void PanelSurface::vsync(bool sync) {
#ifdef SPIDERUI_COCOA
    if (presenter_) {
        presenter_->sync(sync);
        return;
    }
#endif
    if (alpha_)return; // Desktop compositor controls presentation.
    auto mode = sync ? SDL_GPU_PRESENTMODE_VSYNC : SDL_GPU_PRESENTMODE_IMMEDIATE;
    auto* device = renderer_->device();
    if (SDL_WindowSupportsGPUPresentMode(device, window(), mode))
        SDL_SetGPUSwapchainParameters(device, window(), SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode);
}
void PanelSurface::draw(Window& owner, const Callbacks& cb) {
    auto& scene = owner.scene();
    scene_=&scene;
    const Id id = placed_.id;
#ifdef SPIDERUI_COCOA
    if (presenter_) {
        if(auto result=presenter_->poll()) {
            if (!result->displayed) scene.invalidate_surface(id);
            else if (cb.panel_presented) cb.panel_presented(owner, id);
        }
        if (!presenter_->ready())
            return;
    }
#endif
    if(alpha_) {
        auto state=alpha_->present();
        if(state==AlphaPanel::Outcome::Busy)return;
        if(state==AlphaPanel::Outcome::Resized)scene.invalidate_surface(id);
        if(state==AlphaPanel::Outcome::Published && cb.panel_presented)cb.panel_presented(owner, id);
    }
    if(renderer_ && !scene.dirty(id) && renderer_->retry_display(window())) {
        if(cb.panel_presented)cb.panel_presented(owner,id);
        return;
    }
    if (!scene.dirty(id) || (renderer_ && !renderer_->ready()))
        return;
    if (!shown_) {
        if (!SDL_ShowWindow(window()))
            fail("Show panel window");
        shown_ = true;
        // The retained scene may already have been drawn by a different
        // presenter. This window has no backing texture until its first draw.
        scene.invalidate_surface(id);
    }
    int w{}, h{};
    if (!SDL_GetWindowSizeInPixels(window(), &w, &h) || w <= 0 || h <= 0)
        return;
    const auto b = scene.viewport(id);
    const float scale = SDL_GetWindowDisplayScale(window());
    if (!(scale > 0))
        return;
    if (std::abs(w - b.w * scale) > .5f || std::abs(h - b.h * scale) > .5f)
        scene.resize(w / scale, h / scale, id);
    const bool material=placed_.glass && (SDL_GetWindowFlags(window()) & SDL_WINDOW_TRANSPARENT);
#ifdef SPIDERUI_COCOA
    apply_panel_material(window(),material,scene.theme(),scene.glass());
#elif defined(_WIN32)
    const bool frost=material && scene.glass().frost>0;
    if (!backdrop_ || *backdrop_!=std::pair{frost,scene.theme()}) {
        panel_backdrop(window(),frost,scene.theme());
        backdrop_=std::pair{frost,scene.theme()};
    }
#endif
    auto frame = scene.paint(scale, id,material);
    if (cb.prepare_panel_frame) {
        cb.prepare_panel_frame(owner, id, frame, monitor_changed);
        monitor_changed = false;
    }
#ifdef SPIDERUI_COCOA
    if (presenter_) {
        presenter_->submit(std::move(frame), false);
        return;
    }
#endif
    if(alpha_){
        alpha_->submit(std::move(frame));
        return;
    }
    (void)renderer_->draw(frame, scale, window(), false);
    if (!renderer_->pending_display() && cb.panel_presented) cb.panel_presented(owner,id);
}
} // namespace spiderui::detail

#include "alpha_panel.hpp"
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(SPIDERUI_X11)
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#endif

namespace spiderui::detail {
namespace {
#ifdef _WIN32
HWND hwnd(SDL_Window* w) {
    return static_cast<HWND>(
        SDL_GetPointerProperty(SDL_GetWindowProperties(w), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
}
struct Surface {
    HWND handle{};
    HDC dc{};
    HBITMAP bitmap{};
    HGDIOBJ original{};
    void* bytes{};
    int width{}, height{};
    static bool supported(SDL_Window* w) { return hwnd(w) != nullptr; }
    explicit Surface(SDL_Window* w) : handle(hwnd(w)) {
        auto style = GetWindowLongPtrW(handle, GWL_EXSTYLE);
        SetLastError(ERROR_SUCCESS);
        if (!SetWindowLongPtrW(handle, GWL_EXSTYLE, style | WS_EX_LAYERED) && GetLastError() != ERROR_SUCCESS)
            throw std::runtime_error("Create layered panel");
        dc = CreateCompatibleDC(nullptr);
        if (!dc)
            throw std::runtime_error("Create panel bitmap context");
    }
    ~Surface() {
        if (original)
            SelectObject(dc, original);
        if (bitmap)
            DeleteObject(bitmap);
        if (dc)
            DeleteDC(dc);
    }
    void present(const Image& image) {
        const int w = int(image.width), h = int(image.height);
        if (width != w || height != h) {
            BITMAPINFO info{};
            auto& b = info.bmiHeader;
            b.biSize = sizeof(b);
            b.biWidth = w;
            b.biHeight = -h;
            b.biPlanes = 1;
            b.biBitCount = 32;
            b.biCompression = BI_RGB;
            void* data{};
            auto fresh = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
            if (!fresh)
                throw std::runtime_error("Allocate panel pixels");
            auto old = SelectObject(dc, fresh);
            if (!old || old == HGDI_ERROR) {
                DeleteObject(fresh);
                throw std::runtime_error("Select panel pixels");
            }
            if (!original)
                original = old;
            if (bitmap)
                DeleteObject(bitmap);
            bitmap = fresh;
            bytes = data;
            width = w;
            height = h;
        }
        std::memcpy(bytes, image.rgba.data(), image.rgba.size());
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        SIZE size{w, h};
        POINT zero{};
        // A null destination point preserves the *current* desktop origin
        // even if the panel moved since this frame was queued.
        if (!UpdateLayeredWindow(handle, nullptr, nullptr, &size, dc, &zero, 0, &blend, ULW_ALPHA))
            throw std::runtime_error("Present layered panel (" + std::to_string(GetLastError()) + ")");
    }
};
#elif defined(SPIDERUI_X11)
struct Surface {
    Display* display{};
    ::Window handle{};
    XWindowAttributes attributes{};
    GC gc{};
    static bool supported(SDL_Window* w) {
        auto props = SDL_GetWindowProperties(w);
        auto* d =
            static_cast<Display*>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr));
        auto window = static_cast<::Window>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
        XWindowAttributes a{};
        if (!d || !window || !XGetWindowAttributes(d, window, &a) || a.depth != 32 ||
            ImageByteOrder(d) != LSBFirst || a.visual->red_mask != 0x00ff0000 ||
            a.visual->green_mask != 0x0000ff00 || a.visual->blue_mask != 0x000000ff)
            return false;
        const auto name = "_NET_WM_CM_S" + std::to_string(XScreenNumberOfScreen(a.screen));
        auto selection = XInternAtom(d, name.c_str(), True);
        return selection && XGetSelectionOwner(d, selection) != None;
    }
    explicit Surface(SDL_Window* w) {
        auto props = SDL_GetWindowProperties(w);
        display =
            static_cast<Display*>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr));
        handle = static_cast<::Window>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
        if (!display || !handle || !XGetWindowAttributes(display, handle, &attributes) ||
            !(gc = XCreateGC(display, handle, 0, nullptr)))
            throw std::runtime_error("Create X11 palette");
    }
    ~Surface() {
        if (gc)
            XFreeGC(display, gc);
    }
    void present(Image& image) {
        auto* buffer = XCreateImage(display,
                                    attributes.visual,
                                    32,
                                    ZPixmap,
                                    0,
                                    reinterpret_cast<char*>(image.rgba.data()),
                                    image.width,
                                    image.height,
                                    32,
                                    int(image.width * 4));
        if (!buffer)
            throw std::runtime_error("Create X11 palette image");
        XPutImage(display, handle, gc, buffer, 0, 0, 0, 0, image.width, image.height);
        buffer->data = nullptr;
        XDestroyImage(buffer);
        XFlush(display);
    }
};
#else
struct Surface {
    static bool supported(SDL_Window*) { return false; }
    explicit Surface(SDL_Window*) {}
    void present(Image&) {}
};
#endif
} // namespace
bool compositor_positions() {
    const auto* name=SDL_GetCurrentVideoDriver();
    return name && std::string_view(name)=="wayland";
}
bool copy_to_window(SDL_Window* window,const Image& image) {
        auto* surface=SDL_GetWindowSurface(window);
        if(!surface)fail("Acquire compositor surface");
        if(int(image.width)!=surface->w || int(image.height)!=surface->h) {
            return false;
        }
        if(SDL_MUSTLOCK(surface)&&!SDL_LockSurface(surface))fail("Lock compositor surface");
        const bool copied=SDL_ConvertPixels(surface->w,surface->h,SDL_PIXELFORMAT_RGBA32,
                                             image.rgba.data(),int(image.width*4),surface->format,
                                             surface->pixels,surface->pitch);
        if(SDL_MUSTLOCK(surface))SDL_UnlockSurface(surface);
        if(!copied||!SDL_UpdateWindowSurface(window))fail("Present compositor surface");
        return true;
}
struct AlphaPanel::State {
    SDL_Window* window;
    std::unique_ptr<Surface> native;
    Renderer renderer;
    std::function<void()> wake;
    std::mutex lock;
    std::condition_variable cv;
    std::optional<Frame> job;
    std::shared_ptr<Image> output;
    std::exception_ptr error;
    bool waiting{};
    std::jthread thread;

    State(SDL_Window* w, Backend b, std::function<void()> fn)
        : window(w), native(compositor_positions()?nullptr:std::make_unique<Surface>(w)), renderer(b), wake(std::move(fn)),
          thread([this](std::stop_token stop) { work(stop); }) {}
    ~State() {
        {
            std::lock_guard guard(lock);
            thread.request_stop();
        }
        cv.notify_all();
        thread.join();
    }
    void work(std::stop_token stop) {
        for (;;) {
            Frame frame;
            {
                std::unique_lock guard(lock);
                cv.wait(guard, [&] { return stop.stop_requested() || job.has_value(); });
                if (stop.stop_requested())
                    return;
                frame = std::move(*job);
                job.reset();
            }
            try {
                // Both compositors take premultiplied BGRA. The UI target
                // has already accumulated RGB with source-alpha blending.
                auto pixels = renderer.draw(frame, frame.scale, nullptr, true);
                if(native)for (std::size_t i = 0; i < pixels->rgba.size(); i += 4)
                    std::swap(pixels->rgba[i], pixels->rgba[i + 2]);
                std::lock_guard guard(lock);
                output = std::move(pixels);
            } catch (...) {
                std::lock_guard guard(lock);
                error = std::current_exception();
            }
            if (wake)
                wake();
        }
    }
};
bool AlphaPanel::supported(SDL_Window* w) {
    return compositor_positions()||Surface::supported(w);
}
AlphaPanel::AlphaPanel(SDL_Window* w, Backend b, std::function<void()> wake)
    : state_(std::make_unique<State>(w, b, std::move(wake))) {
}
AlphaPanel::~AlphaPanel() = default;
bool AlphaPanel::pending() const {
    return state_->waiting;
}
void AlphaPanel::submit(Frame frame) {
    auto& s = *state_;
    if (s.waiting)
        throw std::logic_error("Panel presentation in progress");
    {
        std::lock_guard guard(s.lock);
        s.job.emplace(std::move(frame));
        s.waiting = true;
    }
    s.cv.notify_one();
}
AlphaPanel::Outcome AlphaPanel::present() {
    auto& s = *state_;
    if (!s.waiting)
        return Outcome::Empty;
    std::shared_ptr<Image> pixels;
    {
        std::lock_guard guard(s.lock);
        if (s.error)
            std::rethrow_exception(s.error);
        if (!s.output)
            return Outcome::Busy;
        s.waiting = false;
        pixels.swap(s.output);
    }
    int w{}, h{};
    if (!SDL_GetWindowSizeInPixels(s.window, &w, &h) || w != int(pixels->width) || h != int(pixels->height))
        return Outcome::Resized;
    if(s.native)s.native->present(*pixels);
    else if(!copy_to_window(s.window,*pixels))return Outcome::Resized;
    return Outcome::Published;
}
} // namespace spiderui::detail

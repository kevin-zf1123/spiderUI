#include <spiderui/tablet.hpp>
#include "tablet_windows.hpp"
#include <algorithm>
#include <map>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <cwchar>
#elif defined(__linux__)
#include <cctype>
#include <filesystem>
#include <fstream>
#endif

namespace spiderui {
#if defined(_WIN32)
namespace {
TabletInfo identify(const POINTER_DEVICE_INFO& info) {
    TabletInfo result;
    auto count=int(wcsnlen(info.productString,POINTER_DEVICE_PRODUCT_STRING_MAX));
    if (const auto length=WideCharToMultiByte(CP_UTF8,0,info.productString,count,nullptr,0,nullptr,nullptr);length>0) {
        result.name.resize(length);
        WideCharToMultiByte(CP_UTF8,0,info.productString,count,result.name.data(),length,nullptr,nullptr);
    }
    RID_DEVICE_INFO raw{};
    UINT bytes=raw.cbSize=sizeof(raw);
    if (GetRawInputDeviceInfoW(info.device,RIDI_DEVICEINFO,&raw,&bytes)!=UINT(-1) && raw.dwType==RIM_TYPEHID) {
        result.model.vendor=raw.hid.dwVendorId;
        result.model.product=raw.hid.dwProductId;
    }
    if (!result.model.vendor) {
        const auto* name=result.name.c_str();
        if (SDL_strcasestr(name,"wacom")) result.model.vendor=0x056a;
        else if (SDL_strcasestr(name,"huion")) result.model.vendor=0x256c;
    }
    return result;
}
Uint32 source_type() {
    static const Uint32 event=SDL_RegisterEvents(1);
    return event;
}
struct Observer {
    HWND window{};
    SDL_WindowID id{};
    HANDLE source{};
    UINT32 pointer{};
    static LRESULT CALLBACK receive(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR tag,DWORD_PTR data) {
        auto& self=*reinterpret_cast<Observer*>(data);
        if (message==WM_NCDESTROY) {
            RemoveWindowSubclass(window,receive,tag);
            self.window=nullptr;
        } else if (message==WM_POINTERENTER || message==WM_POINTERUPDATE || message==WM_POINTERDOWN) {
            const auto pointer=GET_POINTERID_WPARAM(wp);
            if (message!=WM_POINTERUPDATE || self.pointer!=pointer) {
                POINTER_PEN_INFO pen{};
                if (GetPointerPenInfo(pointer,&pen)) {
                    self.pointer=pointer;
                    const auto source=pen.pointerInfo.sourceDevice;
                    if (source!=self.source || message==WM_POINTERENTER) {
                        POINTER_DEVICE_INFO info{};
                        TabletModel model{};
                        if (GetPointerDevice(source,&info)) {
                            try { model=identify(info).model; } catch (...) {}
                        }
                        SDL_Event e{};
                        e.user.type=source_type();
                        e.user.windowID=self.id;
                        e.user.code=int((model.vendor&65535)|((model.product&65535)<<16));
                        if (SDL_PushEvent(&e)) self.source=source;
                    }
                }
            }
        }
        return DefSubclassProc(window,message,wp,lp);
    }
    ~Observer() {
        if (window) RemoveWindowSubclass(window,receive,reinterpret_cast<UINT_PTR>(this));
    }
};
} // namespace
namespace detail {
std::shared_ptr<void> observe_tablets(SDL_Window* window) {
    if (!window || !source_type() || source_type()==Uint32(-1)) return {};
    auto hwnd=static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                       SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr));
    if (!hwnd) return {};
    auto state=std::make_shared<Observer>();
    state->id=SDL_GetWindowID(window);
    auto ptr=reinterpret_cast<UINT_PTR>(state.get());
    if (!SetWindowSubclass(hwnd,Observer::receive,ptr,ptr)) return {};
    state->window=hwnd;
    return state;
}
bool tablet_source(const SDL_Event& e,TabletModel& model) {
    if (e.type<SDL_EVENT_USER || e.type!=source_type()) return false;
    const unsigned code=unsigned(e.user.code);
    model={code&65535,code>>16};
    return true;
}
} // namespace detail
#endif

std::vector<TabletInfo> connected_tablets() {
    std::map<TabletModel,TabletInfo> devices;
#if defined(_WIN32)
    UINT32 n=0;
    if (GetPointerDevices(&n,nullptr) && n) {
        std::vector<POINTER_DEVICE_INFO> entries(n);
        if (!GetPointerDevices(&n,entries.data())) return {};
        for (const auto& e:entries) {
            if (e.pointerDeviceType!=POINTER_DEVICE_TYPE_EXTERNAL_PEN &&
                e.pointerDeviceType!=POINTER_DEVICE_TYPE_INTEGRATED_PEN) continue;
            auto info=identify(e);
            if (info.model.vendor || !info.name.empty()) devices.try_emplace(info.model,std::move(info));
        }
    }
#elif defined(__linux__)
    // sysfs descriptors only. Never open the corresponding input event nodes.
    namespace fs=std::filesystem;
    std::error_code ec;
    for (fs::directory_iterator it("/sys/class/input",ec),end; !ec && it!=end; it.increment(ec)) {
        if (!it->path().filename().string().starts_with("event")) continue;
        auto root=it->path()/"device";
        auto read=[&](const char* leaf) {std::ifstream f(root/leaf);std::string s;std::getline(f,s);return s;};
        TabletInfo tablet;
        if (!(std::ifstream(root/"id/vendor")>>std::hex>>tablet.model.vendor) ||
            !(std::ifstream(root/"id/product")>>std::hex>>tablet.model.product)) continue;
        tablet.name=read("name");
        auto name=tablet.name;
        std::ranges::transform(name,name.begin(),[](unsigned char c){return char(std::tolower(c));});
        if (name.find("stylus")!=name.npos ||
            name.ends_with(" pen") || name.find("tablet pen")!=name.npos) {
            std::error_code err;
            tablet.driver=fs::read_symlink(root/"device/driver",err).filename().string();
            devices.try_emplace(tablet.model,std::move(tablet));
        }
    }
#endif
    std::vector<TabletInfo> list;
    for (auto& [_,device]:devices) list.push_back(std::move(device));
    return list;
}
} // namespace spiderui

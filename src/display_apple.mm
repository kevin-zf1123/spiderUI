#include "internal.hpp"
#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>

namespace spiderui::detail {
namespace {
bool tag(NSView* view, CGColorSpaceRef space) {
    if ([view.layer isKindOfClass:[CAMetalLayer class]]) {
        auto* layer = (CAMetalLayer*)view.layer;
        if (!layer.colorspace || !CFEqual(layer.colorspace, space))
            layer.colorspace = space;
        return true;
    }
    for (NSView* child in view.subviews)
        if (tag(child, space))
            return true;
    return false;
}
} // namespace
// The caller converts its pixels before opting in. Keep the surface tagged
// with the same ICC data so the window compositor does not apply sRGB twice.
bool tag_surface(SDL_Window* window, std::span<const std::uint8_t> icc) {
    @autoreleasepool {
        auto native =
            SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
        auto* host = (__bridge NSWindow*)native;
        if (!host)
            return false;
        CGColorSpaceRef space = icc.empty()
                                    ? CGColorSpaceCreateWithName(kCGColorSpaceSRGB)
                                    : CGColorSpaceCreateWithICCData(
                                          (__bridge CFDataRef)[NSData dataWithBytes:icc.data() length:icc.size()]);
        if (!space)
            return false;
        const bool ok = CGColorSpaceGetModel(space) == kCGColorSpaceModelRGB && tag(host.contentView, space);
        CGColorSpaceRelease(space);
        return ok;
    }
}
} // namespace spiderui::detail

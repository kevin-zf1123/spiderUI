#include "internal.hpp"
#include <CoreText/CoreText.h>
#include <CoreGraphics/CoreGraphics.h>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace spiderui {
namespace {
template <class T> struct Ref {
    T value;
    ~Ref() {
        if (value)
            CFRelease(value);
    }
    operator T() const { return value; }
};
} // namespace
Picture rasterize_text(std::string_view text, float size, std::string_view family) {
    Ref<CFStringRef> str{CFStringCreateWithBytes(
        nullptr, reinterpret_cast<const UInt8*>(text.data()), CFIndex(text.size()), kCFStringEncodingUTF8, false)};
    if (!str.value)
        throw std::invalid_argument("Invalid UTF-8 label");
    if (!(size>0 && std::isfinite(size)))
        throw std::invalid_argument("Invalid text size");
    Ref<CFStringRef> name{family.empty()?nullptr:CFStringCreateWithBytes(
        nullptr, reinterpret_cast<const UInt8*>(family.data()), CFIndex(family.size()), kCFStringEncodingUTF8, false)};
    Ref<CTFontRef> font{name.value ? CTFontCreateWithName(name, size, nullptr)
                                   : CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, size, nullptr)};
    if (!font.value)
        throw std::runtime_error("Cannot create a font");
    const void* keys[] = {kCTFontAttributeName, kCTForegroundColorFromContextAttributeName};
    const void* values[] = {font.value, kCFBooleanTrue};
    Ref<CFDictionaryRef> attrs{CFDictionaryCreate(
        nullptr, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks)};
    Ref<CFAttributedStringRef> label{CFAttributedStringCreate(nullptr, str, attrs)};
    Ref<CTLineRef> line{CTLineCreateWithAttributedString(label)};
    CGFloat ascent{}, descent{}, leading{};
    const auto width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
    if (!(width >= 0 && width < UINT32_MAX - 3 && ascent + descent < UINT32_MAX - 3))
        throw std::length_error("Text dimensions");
    auto image = std::make_shared<Image>(std::uint32_t(std::ceil(width)) + 2,
                                         std::uint32_t(std::ceil(ascent + descent)) + 2);
    Ref<CGColorSpaceRef> space{CGColorSpaceCreateDeviceRGB()};
    Ref<CGContextRef> context{
        CGBitmapContextCreate(image->rgba.data(),
                              image->width,
                              image->height,
                              8,
                              std::size_t(image->width) * 4,
                              space,
                              CGBitmapInfo(kCGImageAlphaPremultipliedLast) | kCGBitmapByteOrder32Big)};
    if (!context.value)
        throw std::runtime_error("Cannot create text bitmap");
    CGContextSetRGBFillColor(context, 1, 1, 1, 1);
    CGContextSetTextPosition(context, 1, std::ceil(descent) + 1);
    CTLineDraw(line, context);
    return image;
}
} // namespace spiderui

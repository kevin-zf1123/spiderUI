#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "internal.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace spiderui {
namespace {
struct RasterContext {
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font{};
    HBITMAP bitmap{};
    ~RasterContext() {
        if (dc)
            DeleteDC(dc);
        if (bitmap)
            DeleteObject(bitmap);
        if (font)
            DeleteObject(font);
    }
};
} // namespace
Picture rasterize_text(std::string_view text, float px, std::string_view family) {
    if (text.size() > INT_MAX || !(px >= 0 && double(px) < INT_MAX))
        throw std::length_error("Text dimensions");
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), nullptr, 0);
    if (!n)
        throw std::invalid_argument("Invalid UTF-8 label");
    std::wstring s(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), s.data(), n);
    std::wstring face=L"Segoe UI";
    if (!family.empty()) {
        if (family.size()>INT_MAX)
            throw std::invalid_argument("Invalid font name");
        auto count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, family.data(), int(family.size()), nullptr, 0);
        if (!count)
            throw std::invalid_argument("Invalid UTF-8 font name");
        face.resize(count);
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, family.data(), int(family.size()), face.data(), count);
    }
    RasterContext c;
    c.font = CreateFontW(-std::max(1, int(std::round(px))),
                         0,
                         0,
                         0,
                         FW_NORMAL,
                         FALSE,
                         FALSE,
                         FALSE,
                         DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS,
                         CLIP_DEFAULT_PRECIS,
                         ANTIALIASED_QUALITY,
                         DEFAULT_PITCH,
                         face.c_str());
    if (!c.dc || !c.font || !SelectObject(c.dc, c.font))
        throw std::runtime_error("Cannot create a font");
    SIZE size{};
    if (!GetTextExtentPoint32W(c.dc, s.data(), n, &size) || size.cx < 0 || size.cy < 0 || size.cx > INT_MAX - 2 ||
        size.cy > INT_MAX - 2)
        throw std::length_error("Invalid label size");
    auto image = std::make_shared<Image>(size.cx + 2, size.cy + 2);
    BITMAPINFO info{};
    auto& b = info.bmiHeader;
    b.biSize = sizeof(b);
    b.biWidth = LONG(image->width);
    b.biHeight = -LONG(image->height);
    b.biPlanes = 1;
    b.biBitCount = 32;
    b.biCompression = BI_RGB;
    void* pixels{};
    c.bitmap = CreateDIBSection(c.dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!c.bitmap || !pixels || !SelectObject(c.dc, c.bitmap))
        throw std::runtime_error("Create label bitmap");
    std::fill_n(static_cast<unsigned char*>(pixels), image->rgba.size(), 0);
    SetBkMode(c.dc, TRANSPARENT);
    SetTextColor(c.dc, RGB(255, 255, 255));
    if (!TextOutW(c.dc, 1, 1, s.data(), n))
        throw std::runtime_error("Rasterize label");
    GdiFlush();
    for (std::size_t i = 0; i < image->rgba.size(); i += 4)
        image->rgba[i + 3] = static_cast<const unsigned char*>(pixels)[i + 1];
    return image;
}
} // namespace spiderui

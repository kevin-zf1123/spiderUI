#include "internal.hpp"
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace spiderui {
namespace {
struct Face {
    FT_Library library{};
    FT_Face face{};
    ~Face() {
        if (face)
            FT_Done_Face(face);
        if (library)
            FT_Done_FreeType(library);
    }
};
} // namespace
Picture rasterize_text(std::string_view text, float size, std::string_view family) {
    if (text.size() > INT_MAX || !(size > 0 && double(size) < INT_MAX))
        throw std::length_error("Text dimensions");
    using Pattern = std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)>;
    using Charset = std::unique_ptr<FcCharSet, decltype(&FcCharSetDestroy)>;
    using Buffer = std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)>;
    Buffer buf(hb_buffer_create(), hb_buffer_destroy);
    hb_buffer_add_utf8(buf.get(), text.data(), int(text.size()), 0, int(text.size()));
    hb_buffer_guess_segment_properties(buf.get());
    Pattern query(FcPatternCreate(), FcPatternDestroy);
    Charset chars(FcCharSetCreate(), FcCharSetDestroy);
    if (!query || !chars)
        throw std::bad_alloc();
    std::string name(family.empty()?std::string_view{"sans-serif"}:family);
    FcPatternAddString(query.get(), FC_FAMILY, reinterpret_cast<const FcChar8*>(name.c_str()));
    FcPatternAddDouble(query.get(), FC_PIXEL_SIZE, size);
    unsigned n{};
    auto* glyphs = hb_buffer_get_glyph_infos(buf.get(), &n);
    for (unsigned i = 0; i < n; ++i)
        FcCharSetAddChar(chars.get(), glyphs[i].codepoint);
    FcPatternAddCharSet(query.get(), FC_CHARSET, chars.get());
    FcConfigSubstitute(nullptr, query.get(), FcMatchPattern);
    FcDefaultSubstitute(query.get());
    FcResult result{};
    Pattern match(FcFontMatch(nullptr, query.get(), &result), FcPatternDestroy);
    FcChar8* path{};
    int index{};
    if (!match || FcPatternGetString(match.get(), FC_FILE, 0, &path) != FcResultMatch)
        throw std::runtime_error("No system font for label");
    FcPatternGetInteger(match.get(), FC_INDEX, 0, &index);
    Face f;
    if (FT_Init_FreeType(&f.library) ||
        FT_New_Face(f.library, reinterpret_cast<const char*>(path), index, &f.face))
        throw std::runtime_error("Load system typeface");
    // A bitmap fallback (for example an X11 CJK font) can be the only
    // match for this label. It accepts only its advertised strike sizes.
    const bool fixed = !FT_IS_SCALABLE(f.face) && f.face->num_fixed_sizes > 0;
    if (fixed) {
        const auto* first = f.face->available_sizes;
        const auto* best = std::min_element(first, first + f.face->num_fixed_sizes,
            [size](const FT_Bitmap_Size& a, const FT_Bitmap_Size& b) {
                return std::abs(double(a.y_ppem) - 64.0 * size) < std::abs(double(b.y_ppem) - 64.0 * size);
            });
        if (FT_Select_Size(f.face, int(best - first)))
            throw std::runtime_error("Select bitmap font size");
    } else if (FT_Set_Pixel_Sizes(f.face, 0, unsigned(std::ceil(size)))) {
        throw std::runtime_error("Set system typeface size");
    }
    std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)> font(hb_ft_font_create_referenced(f.face),
                                                                hb_font_destroy);
    hb_shape(font.get(), buf.get(), nullptr, 0);
    glyphs = hb_buffer_get_glyph_infos(buf.get(), &n);
    const auto* positions = hb_buffer_get_glyph_positions(buf.get(), nullptr);
    std::int64_t width = 0;
    for (unsigned i = 0; i < n; ++i)
        width += positions[i].x_advance;
    const auto& metrics = f.face->size->metrics;
    const auto height = (metrics.ascender - metrics.descender + 63) / 64;
    if (width < 0 || width / 64 > INT_MAX - 4 || height < 0 || height > INT_MAX - 4)
        throw std::length_error("Label dimensions");
    auto pic = std::make_shared<Image>((width + 63) / 64 + 2, height + 2);
    std::int64_t pen = 64;
    for (unsigned i = 0; i < n; pen += positions[i++].x_advance) {
        if (FT_Load_Glyph(f.face, glyphs[i].codepoint, FT_LOAD_RENDER | (fixed ? 0 : FT_LOAD_NO_BITMAP)))
            continue;
        const auto& glyph = *f.face->glyph;
        const auto& bitmap = glyph.bitmap;
        if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY && bitmap.pixel_mode != FT_PIXEL_MODE_MONO)
            continue;
        const auto left = (pen + positions[i].x_offset) / 64 + glyph.bitmap_left;
        const auto top = 1 + (metrics.ascender - positions[i].y_offset) / 64 - glyph.bitmap_top;
        for (unsigned y = 0; y < bitmap.rows; ++y)
            for (unsigned x = 0; x < bitmap.width; ++x) {
                if (left + x < 0 || top + y < 0 || left + x >= pic->width || top + y >= pic->height)
                    continue;
                auto& dst = pic->rgba[(std::size_t(top + y) * pic->width + left + x) * 4 + 3];
                const auto* row = bitmap.buffer + std::ptrdiff_t(y) * bitmap.pitch;
                const auto alpha = bitmap.pixel_mode == FT_PIXEL_MODE_GRAY ? row[x]
                    : std::uint8_t((row[x / 8] & (0x80u >> (x % 8))) ? 255 : 0);
                dst = std::max(dst, alpha);
            }
    }
    return pic;
}
} // namespace spiderui

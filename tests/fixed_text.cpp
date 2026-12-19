#include <spiderui/text.hpp>
#include <fontconfig/fontconfig.h>
#include <iostream>
#include <memory>
#include <stdexcept>

int main(int argc, char** argv) try {
    std::unique_ptr<FcConfig, decltype(&FcConfigDestroy)> fonts(FcConfigCreate(), FcConfigDestroy);
    if (argc != 2 || !fonts ||
        !FcConfigAppFontAddFile(fonts.get(), reinterpret_cast<const FcChar8*>(argv[1])) ||
        !FcConfigSetCurrent(fonts.get()))
        throw std::runtime_error("Could not load the fixed-size test font");

    // The only strike is 8 pixels high. A UI label can request any size.
    for (float size : {8.f, 13.5f}) {
        auto image = spiderui::rasterize_text("AA", size, "spiderUI Fixed");
        unsigned ink = 0;
        for (std::size_t i = 3; i < image->rgba.size(); i += 4)
            ink += image->rgba[i] == 255;
        if (ink != 44 || image->width != 22 || image->height != 10)
            throw std::runtime_error("Incorrect bitmap mask, advance or selected strike");
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

#include <spiderui/window.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <iostream>
#include <stdexcept>
using namespace spiderui;
void check(bool b, const char* s) {
    if (!b)
        throw std::runtime_error(s);
}
#if defined(__APPLE__) && !defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
void compare_interactive(Offscreen& reference) {
    WindowOptions options;
    options.width = 410;
    options.height = 236;
    options.hidden = true;
    options.low_latency = true;
    Callbacks cb;
    Picture expected;
    int count = 0;
    bool change = false;
    cb.start = [&](Window& window) {
        Widget w{1, 0, Kind::Canvas, {0, 0, 410, 236}};
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0x262931));
            p.box({20, 15, 48, 68}, Color::rgb(change ? 0x2933ea : 0xe90d82), 4);
            p.box({145, 78, 20, 118}, Color::rgb(0x0fb082));
            p.glass({114, 80, 210, 85}, Color::rgb(0x7799d8, .4f), 12, Glass{});
            p.text({122, 108, 190, 25}, "Ink  •  へちま", Color::rgb(0xfcfcfe), 16, Align::Center);
        };
        window.scene().put(w);
    };
    cb.prepare_frame = [&](Window&, Frame& frame) { expected = reference.render(frame, frame.scale); };
    std::function<void(Window&)> capture = [&](Window& window) {
        window.request_capture([&, win = &window](Picture result) {
            check(result && expected && result->width == expected->width && result->height == expected->height,
                  "interactive Metal dimensions");
            check(result->rgba == expected->rgba, "interactive Metal and reference differ");
            if (++count == 1) {
                change = true;
                win->scene().invalidate(1, {20, 15, 48, 68});
                capture(*win);
            } else
                win->close();
        });
    };
    cb.layout = [&](Window& w) {
        if (!count)
            capture(w);
    };
    check(run(options, std::move(cb)) == 0 && count == 2, "incomplete interactive frames");
}
#endif
// Compare an evolving retained target with a cold render after moving content
// below two separated lenses and a third lens that straddles the first two.
void refracted_damage(Offscreen& retained) {
    auto art=std::make_shared<Image>(2048,512);
    for(unsigned y=0;y<art->height;++y)for(unsigned x=0;x<art->width;++x) {
        auto* px=art->rgba.data()+4*(y*art->width+x);
        px[0]=x%5?241:10;
        px[1]=((x+y)%3)?33:205;
        px[2]=y%255;
        px[3]=x%7?255:98;
    }
    auto make=[&](float x,float frost,bool overlap) {
        Frame f{{0,0,512,128}};
        f.scale=1.5f;
        f.damage.push_back(f.viewport);
        Painter p(f,f.viewport);
        p.box(f.viewport,Color::rgb(0xf2fbff));
        p.image(f.viewport,art);
        p.box({x,35,8,60},Color::rgb(0x207b43),3);
        Glass g;
        g.frost=frost;
        for(float left:{16.f,277.f}) {
            p.glass({left,14.5f,214,93},Color::rgb(0x32799d,.1f),18,g);
            p.box({left+12,32,100,20},Color::rgb(0x242526,.48f),6);
        }
        if(overlap)p.glass({176,23,160,81},Color::rgb(0xfefefe,.2f),21,g);
        return f;
    };
    for(auto frost:{0.f,2.5f})for(bool overlap:{false,true}) {
        auto initial=make(185,frost,overlap);
        auto old=retained.render(initial,initial.scale);
        auto f=make(202,frost,overlap);
        auto changed=retained.render(f,f.scale);
        Offscreen cold;
        auto expected=cold.render(f,f.scale);
        check(old->rgba!=changed->rgba,"moving image below glass did not update");
        check(expected->rgba==changed->rgba,"retained and cold refraction differ");
        check(retained.render(f,f.scale)->rgba==changed->rgba,"static glass changed color twice");
    }
    // Alternating high-resolution bands average to 50% at the device pixel
    // centers. A refracted ray must recover their subpixel variation.
    Frame f{{0,0,192,100}};
    f.damage.push_back(f.viewport);
    auto bands=std::make_shared<Image>(384,200);
    for(std::size_t p=0;p<bands->rgba.size();p+=4) {
        auto shade=(p/4)%2?255:0;
        bands->rgba[p]=bands->rgba[p+1]=bands->rgba[p+2]=std::uint8_t(shade);
        bands->rgba[p+3]=255;
    }
    Painter p(f,f.viewport);
    p.box(f.viewport,Color::rgb(0));
    p.image(f.viewport,bands);
    Glass clear;
    clear.highlight=clear.caustic=clear.frost=clear.dispersion=0;
    p.glass({31,9,131,80},Color::rgb(0,0),15,clear);
    auto result=retained.render(f,1);
    auto band=[&](int x){return result->rgba[(50*result->width+x)*4];};
    int variation=0;
    for(int x=33;x<41;++x)variation+=std::abs(int(band(x))-128);
    check(variation>25,"lost subpixel detail under the clear rim");
    check(std::abs(int(band(44))-128)<=2,"flat part introduced a seam");
    // A drawing commonly has a translucent paper shadow over the window.
    // That constant color cannot destroy the high-frequency source signal.
    Frame shadow{f.viewport};
    shadow.damage.push_back(shadow.viewport);
    Painter paper(shadow, shadow.viewport);
    paper.box(shadow.viewport, Color::rgb(0xe5e8ee));
    paper.box({0,3,192,100}, Color::rgb(0, .18f));
    paper.transformed_image(f.viewport, bands, {});
    paper.glass({31,9,131,80},Color::rgb(0,0),15,clear);
    auto shaded=retained.render(shadow,1);
    for(int x=33;x<46;++x)
        check(shaded->rgba[(50*shaded->width+x)*4]==band(x),
              "a flat paper shadow forced the lens to sample the screen grid");
    auto transparent=std::make_shared<Image>(384,200);
    shadow.draws[2].image=transparent;
    shaded=retained.render(shadow,1);
    for(int i=0;i<3;++i) {
        auto channel=[&](int x){return int(shaded->rgba[(50*shaded->width+x)*4+i]);};
        check(std::abs(channel(27)-channel(52))<=1,"paper shadow was lost through a transparent drawing");
    }
}
void frosted_source_detail(Offscreen& retained) {
    // With a 2:1 reduction every unfiltered screen pixel contains the same
    // grey. The original image still has resolvable detail under a light frost.
    auto art=std::make_shared<Image>(1152,512);
    for(std::size_t i=0;i<art->rgba.size();i+=4) {
        auto c=(i/4)%2?255:0;
        art->rgba[i]=art->rgba[i+1]=art->rgba[i+2]=std::uint8_t(c);
        art->rgba[i+3]=255;
    }
    for(float pan : {0.f, -1.f, -37.f, -37.5f, -38.f}) {
        Frame f{{0,0,512,256}};
        f.damage.push_back(f.viewport);
        Painter p(f,f.viewport);
        p.box(f.viewport,Color::rgb(0xe5e8ee));
        p.box({pan,3,576,256},Color::rgb(0,.18f));
        p.image({pan,0,576,256},art);
        Glass glass;
        glass.frost=.51f;
        glass.highlight=glass.caustic=glass.dispersion=0;
        for(float x : {39.f,331.f})p.glass({x,76,112,72},Color::rgb(0,0),15,glass);
        auto image=retained.render(f);
        Offscreen cold;
        check(image->rgba==cold.render(f)->rgba,"a moving frosted region read a stale source tile");
        for(int left : {39,331}) {
            auto channel=[&](int x){return int(image->rgba[(112*image->width+x)*4]);};
            int variation=0;
            for(int x=left+1;x<left+10;++x)variation+=std::abs(channel(x)-128);
            check(variation>5,"a frosted rim discarded high-resolution drawing detail");
            check(std::abs(channel(left+15)-128)<=2,"a cropped frost tile shifted the flat interior");
        }
    }
    // Together these tiles are larger than the viewport. A highlight can
    // invalidate just the last pane without changing its sampling grid.
    auto group=[&](float x) {
        Frame f{{0,0,512,256}};
        f.damage.push_back(f.viewport);
        Painter p(f,f.viewport);
        p.box(f.viewport,Color::rgb(0));
        p.image({0,0,576,256},art);
        Glass g;
        g.frost=.51f;
        g.highlight=g.caustic=g.dispersion=0;
        for(float left : {24.f,185.f,346.f})p.glass({left,82,128,88},Color::rgb(0,0),15,g);
        p.box({x,113,25,7},Color::rgb(0xf2684f));
        return f;
    };
    retained.render(group(396));
    Offscreen cold;
    check(retained.render(group(398))->rgba==cold.render(group(398))->rgba,
          "a partial repaint changed which frosted panes retained drawing detail");

    // Compare a distant tile to an explicitly cropped drawing. The color
    // and alpha vary on both axes, so an incorrect origin cannot cancel out.
    auto image=std::make_shared<Image>(1024,512);
    auto cut=std::make_shared<Image>(384,256);
    for(unsigned y=0;y<image->height;++y)for(unsigned x=0;x<image->width;++x) {
        auto* v=image->rgba.data()+4*(y*image->width+x);
        v[0]=(3*x+y)%255;v[1]=(x+11*y)%237;v[2]=x%9?57:215;v[3]=(x+y)%123+125;
        if(x>=448 && x<832 && y>=192 && y<448)
            std::copy_n(v,4,cut->rgba.data()+4*((y-192)*cut->width+x-448));
    }
    auto lens=[&](bool cropped) {
        Frame f{{0,0,512,256}};
        f.damage.push_back(f.viewport);
        Painter p(f,f.viewport);
        p.box(f.viewport,Color::rgb(0xf4dacc));
        p.box({0,3,512,256},Color::rgb(0,.18f));
        const Affine transform{{-1,0},{0,1},{512.25f,.375f}};
        p.transformed_image(cropped?Rect{224,96,192,128}:f.viewport,cropped?cut:image,transform);
        Glass g;
        g.frost=2.4f;
        g.distance=2;
        g.index=1.28f;
        g.wavelengths=5;
        p.glass({152,130,80,56},Color::rgb(0,0),13,g);
        return retained.render(f);
    };
    auto a=lens(false),b=lens(true);
    for(int y=130;y<186;++y)for(int x=152;x<232;++x)for(int c=0;c<3;++c) {
        const auto i=(y*512+x)*4+c;
        check(std::abs(int(a->rgba[i])-b->rgba[i])<=2,"source tile origin, flip, halo or alpha changed the lens");
    }
}
void daylight_dispersion(Offscreen& renderer) {
    auto render=[&](unsigned count,bool slit,float dispersion) {
        Frame f{{0,0,144,72}};
        f.damage.push_back(f.viewport);
        Painter p(f,f.viewport);
        p.box(f.viewport,Color::rgb(slit?0:0x4d94c0));
        if(slit)p.box({30,0,2,72},Color::rgb(0xffffff));
        Glass g;
        g.wavelengths=count;
        g.bevel=22;g.thickness=30;g.distance=45;
        g.index=1.28f;g.tension=0;g.dispersion=dispersion;
        g.frost=g.highlight=g.caustic=0;
        p.glass({6,3,132,66},Color::rgb(0,0),22,g);
        return renderer.render(f,1);
    };
    const auto no_dispersion=render(3,true,0);
    Picture previous;
    for(auto bands:{3u,5u,15u}) {
        auto uniform=render(bands,false,.1f);
        for(int x=7;x<50;++x) {
            const auto* c=uniform->rgba.data()+4*(36*144+x);
            check(std::abs(c[0]-77)<=1 && std::abs(c[1]-148)<=1 && std::abs(c[2]-192)<=1,
                  "D65 integration tinted a uniform backdrop");
        }
        auto slit=render(bands,true,.1f);
        int fringe=0;
        for(int x=7;x<28;++x) {
            const auto* c=slit->rgba.data()+4*(36*144+x);
            fringe+=std::abs(c[0]-c[2]);
        }
        check(fringe>50,"white slit did not disperse");
        if(previous)check(slit->rgba!=previous->rgba,"spectral quality left the slit unchanged");
        previous=slit;
        check(no_dispersion->rgba==render(bands,true,0)->rgba,"index-matched spectrum introduced fringes");
    }
}
void moving_source(Offscreen& retained) {
    auto make_image=[](int phase) {
        auto art=std::make_shared<Image>(336,176);
        for(unsigned y=0;y<art->height;++y)for(unsigned x=0;x<art->width;++x) {
            auto* p=art->rgba.data()+(y*art->width+x)*4;
            p[0]=(x+phase)%7?20:224;p[1]=(x+3*y+phase)%255;p[2]=unsigned(255-y);
            p[3]=(x+y)%6?248:30;
        }
        return art;
    };
    const auto a=make_image(0),b=make_image(17);
    auto make=[&](int step) {
        Frame f{{0,0,512,232}};
        f.damage.push_back(f.viewport);
        Painter p(f,f.viewport);
        p.box(f.viewport,Color::rgb(step<4?0x1c3941:0xe9daca));
        p.image({step==0?0.f:-10.25f,-12,step<2?544.f:554.f,256},step<3?a:b);
        p.box({step>=6?45.f:202.f,57,15,70},Color::rgb(0xc96113),4);
        Glass g;
        g.frost=step<5?3.f:4.5f;
        g.wavelengths=5;
        for(float x:{24.f,330.f})p.glass({x,23,150,170},Color::rgb(0,0),21,g);
        // Two button highlights change without disturbing the middle of
        // the image. Both lenses must have the same inputs as on a cold draw.
        for(float x:{47.f,373.f})p.box({x+step,92,37,8},Color::rgb(0xf2684f),2);
        return f;
    };
    for(int i=0;i<8;++i) {
        const auto frame=make(i);
        const auto actual=retained.render(frame);
        Offscreen cold;
        check(actual->rgba==cold.render(frame)->rgba,
              "a pan, zoom, new source, tint, frost, occlusion or split repaint used a stale backdrop");
    }
}
// Exercise the actual label shaper, glass renderer and glyph interiors.
// Time only foreground selection and command generation, without readback.
void adaptive_captions(Offscreen& renderer) {
    using clock = std::chrono::steady_clock;
    constexpr Rect screen{0, 0, 768, 68}, capsule{22, 14, 724, 38}, text{35, 14, 698, 38};
    const std::string title = "作画時間 06:12:38    •    Shot A0012   /   3507 × 2481 px     —     STAR 0.6.0";
    auto start_frame = [&] {
        Frame f{screen, 2};
        f.damage.push_back(screen);
        return f;
    };
    auto mask = start_frame();
    Painter ref(mask, screen);
    ref.box(screen, Color::rgb(0));
    ref.text(text, title, Color::rgb(0xffffff), 15, Align::Center);
    const auto glyph = renderer.render(mask, 2);
    auto luma = [](const std::uint8_t* p) {
        auto channel = [](double n) {
            n /= 255.;
            return n <= .04045 ? n / 12.92 : std::pow((n + .055) / 1.055, 2.4);
        };
        return .2126 * channel(p[0]) + .7152 * channel(p[1]) + .0722 * channel(p[2]);
    };
    for (unsigned pattern = 0; pattern < 12; ++pattern) {
        auto picture = std::make_shared<Image>(768, 68);
        unsigned seed = 103;
        for (unsigned y = 0; y < 68; ++y)
            for (unsigned x = 0; x < 768; ++x) {
                seed = 1664525u * seed + 1013904223u;
                auto offset = 4 * (y * 768 + x);
                const auto v = pattern == 0   ? 0u
                               : pattern == 1 ? 255u
                               : pattern == 2 ? (x < 384 ? 0u : 255u)
                               : pattern == 3 ? ((x / 22 % 2) * 255)
                               : pattern == 4 ? (((x / 4 + y / 4) % 2) * 255)
                                              : seed >> 24;
                for (int k = 0; k < 3; ++k)
                    picture->rgba[offset + k] = std::uint8_t(v);
                if (pattern == 6 || pattern == 7) {
                    const auto dark = (x / 43 + (pattern - 6) * y / 12) % 2 == 0;
                    picture->rgba[offset] = dark ? 22 : 245;
                    picture->rgba[offset + 1] = dark ? 31 : 188;
                    picture->rgba[offset + 2] = dark ? 107 : 90;
                } else if (pattern >= 8) {
                    const auto gray = pattern == 8    ? unsigned(255 * x / 767)
                                      : pattern == 9  ? unsigned(102 + (x / 30) % 4 * 10)
                                      : pattern == 10 ? unsigned(255 - (x + y) % 25)
                                                      : unsigned((x + y) % 40);
                    for (int k = 0; k < 3; ++k)
                        picture->rgba[offset + k] = std::uint8_t(gray);
                }
                picture->rgba[offset + 3] = 255;
            }
        auto f = start_frame();
        f.panel_glass =
            PanelGlass{Glass{}, pattern > 6 ? Color::rgb(0xecf2ff, .24f) : Color::rgb(0x293040, .27f), Color::rgb(0)};
        Painter p(f, screen);
        p.image(screen, picture);
        p.capsule(capsule, Color::rgb(0));
        auto background = renderer.render(f, 2);
        const auto before = f.draws.size();
        std::vector<double> times;
        for (int i = -4; i < 256; ++i) {
            f.draws.resize(before);
            auto begin = clock::now();
            p.contrast_text(text, title, Color::rgb(0), 15, Align::Center);
            if (i >= 0)
                times.push_back(std::chrono::duration<double, std::micro>(clock::now() - begin).count());
        }
        auto painted = renderer.render(f, 2);
        std::vector<double> contrast;
        for (std::size_t j = 0; j < painted->rgba.size(); j += 4)
            if (glyph->rgba[j] >= 240) {
                const auto a = luma(background->rgba.data() + j), b = luma(painted->rgba.data() + j);
                contrast.push_back((std::max(a, b) + .05) / (std::min(a, b) + .05));
            }
        std::ranges::sort(contrast);
        std::ranges::sort(times);
        check(!contrast.empty(), "caption has no measurable ink");
        std::cout << "pattern " << pattern << " core pixels " << contrast.size()
                  << " p05=" << contrast[contrast.size() / 20] << " median=" << contrast[contrast.size() / 2]
                  << " ratio>=4.5="
                  << double(contrast.end() - std::lower_bound(contrast.begin(), contrast.end(), 4.5)) / contrast.size()
                  << " cpu p50=" << times[128] << " p95=" << times[243] << " us\n";
        check(contrast[contrast.size() / 2] >= 4.5, "caption lost contrast with the rendered panel");
    }
}
int main(int argc, char**) {
    try {
        Offscreen renderer(argc > 1 ? Backend::Vulkan : Backend::Automatic);
        adaptive_captions(renderer);
        refracted_damage(renderer);
        frosted_source_detail(renderer);
        daylight_dispersion(renderer);
        moving_source(renderer);
        {
            // Rotate channels through a cube with a row boundary between
            // blue slices seven and eight. Preserve alpha over black.
            constexpr unsigned side = 16;
            auto lut = std::make_shared<Image>(8 * side, 2 * side);
            for (unsigned b = 0; b < side; ++b)
                for (unsigned g = 0; g < side; ++g)
                    for (unsigned r = 0; r < side; ++r) {
                        auto k = 4 * ((g + b / 8 * side) * lut->width + r + b % 8 * side);
                        lut->rgba[k] = b * 17;
                        lut->rgba[k + 1] = r * 17;
                        lut->rgba[k + 2] = g * 17;
                    }
            auto pixels = std::make_shared<Image>(3, 1);
            pixels->rgba = {91, 245, 129, 255, 255, 0, 255, 255, 222, 136, 0, 128};
            Frame movie{{0, 0, 96, 32}};
            movie.damage.push_back(movie.viewport);
            Painter draw(movie, movie.viewport);
            draw.box(movie.viewport, Color::rgb(0));
            draw.image(movie.viewport, pixels, 1, Sampling::Nearest);
            movie.draws.back().color_cube = lut;
            auto graded = renderer.render(movie);
            auto check_pixel = [&](int col, int r, int g, int b) {
                auto c = graded->rgba.data() + 4 * (16 * 96 + 16 + 32 * col);
                check(std::abs(c[0] - r) <= 1 && std::abs(c[1] - g) <= 1 && std::abs(c[2] - b) <= 1,
                      "display cube lost RGB, alpha or slice interpolation");
            };
            check_pixel(0, 129, 91, 245);
            check_pixel(1, 255, 255, 0);
            check_pixel(2, 0, 111, 68);
            movie.draws.back().color_cube.reset();
            graded = renderer.render(movie);
            check_pixel(0, 91, 245, 129);
        }
        {
            auto ink = std::make_shared<Image>(1, 1), back = std::make_shared<Image>(1, 1);
            ink->rgba = {243, 32, 18, 255};
            back->rgba = {10, 39, 217, 255};
            Frame sheet{{0, 0, 180, 200}};
            sheet.damage.push_back(sheet.viewport);
            Painter draw(sheet, sheet.viewport);
            draw.box(sheet.viewport, Color::rgb(0));
            draw.paper({10, 10, 160, 180}, ink, {}, .53f, .078f, 0, PaperFace::Front);
            draw.paper({10, 10, 160, 180}, back, {}, .53f, .078f, 0, PaperFace::Back);
            auto result = renderer.render(sheet);
            auto channel = [&](int y, int c) { return result->rgba[4 * (y * result->width + 90) + c]; };
            check(channel(24, 0) < 3 && channel(118, 2) > 180 && channel(118, 0) < 40 && channel(177, 0) > 175 &&
                      channel(177, 2) < 40,
                  "folded paper lost its front or back texture");
        }
        {
            auto source = std::make_shared<Image>(2, 2);
            source->rgba = {255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,0,255};
            Frame frame{{0,0,100,110}};
            frame.damage.push_back(frame.viewport);
            Painter p(frame, frame.viewport);
            p.box(frame.viewport, Color::rgb(0));
            p.projected_image(source, {120,0,20, 0,80,20, 1,0,1}, 1, Sampling::Nearest);
            auto result = renderer.render(frame);
            auto at = [&](int x, int y) {
                const auto* v = result->rgba.data() + 4 * (y * result->width + x);
                return (int(v[0]) << 16) | (int(v[1]) << 8) | v[2];
            };
            // The color boundary is x=53 1/3 at u=.5, not the midpoint of
            // the projected span (45). Check both sides of the strip seam.
            check(at(49,27)==0xff0000 && at(57,24)==0x00ff00 &&
                  at(49,49)==0x0000ff && at(57,49)==0xffff00 &&
                  at(64,72)==0 && at(15,40)==0, "perspective image interpolation or clip");
        }
        Scene scene;
        for(float scale : {1.f,2.f}) {
            Scene chart;
            chart.resize(128,36);
            float position=0;
            Widget grid{1,0,Kind::Canvas,{0,0,128,36}};
            grid.paint=[&](Painter& paint,Rect r) {
                paint.box(r,Color::rgb(0));
                paint.box(paint.pixel_bounds({position,0,.45f,r.h}),Color::rgb(0xffffff));
            };
            chart.put(grid);
            for (int i=0;i<16;++i) {
                position=40+i/16.f;
                chart.invalidate();
                auto frame=renderer.render(chart.paint(scale),scale);
                unsigned energy{};
                for(unsigned x=0;x<frame->width;++x) energy+=frame->rgba[(10*frame->width+x)*4];
                check(energy==255,"a scrolling hairline changed brightness between device pixels");
            }
        }
        // On a Retina surface, 2.5 points used to place a second isolated
        // copy five device pixels away. A single line should fall off
        // continuously on either axis, including at half-pixel offsets.
        for (bool vertical : {false,true}) {
            Scene frost;
            frost.resize(96,96);
            Widget chart{1,0,Kind::Canvas,{0,0,96,96}};
            chart.paint=[vertical](Painter& p,Rect b){
                p.box(b,Color::rgb(0));
                p.box(vertical ? Rect{48,0,.5f,96}:Rect{0,48,96,.5f},Color::rgb(0xffffff));
                Glass g;
                g.frost=2.5f;
                g.highlight=0;
                p.glass({12,12,72,72},{0,0,0,0},10,g);
            };
            frost.put(chart);
            auto output=renderer.render(frost.paint(2),2);
            auto at=[&](unsigned offset) {
                const auto x=96+(vertical?offset:0);
                const auto y=96+(vertical?0:offset);
                return output->rgba[4*(y*output->width+x)];
            };
            check(at(0)>at(5) && at(5)>0, "frost did not spread a single device pixel");
            for (unsigned x=1;x<=10;++x)
                check(at(x)<=at(x-1),"secondary line in frosted glass");
        }
        scene.resize(380, 220);
        Widget w{1, 0, Kind::Canvas, {0, 0, 380, 220}};
        bool changed = false;
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, {0, 0, 1, 1});
            for (int i = 0; i < 20; ++i)
                p.box({float(i * 12 + 74), 35, 5, 150}, {0, 1, 0, 1});
            p.box({8, 8, 20, 15}, changed ? Color{1, 0, 0, 1} : Color{0, 1, 0, 1});
        };
        scene.put(w);
        auto a = renderer.render(scene.paint());
        check(a->rgba[0] == 0 && a->rgba[2] == 255 && a->rgba[3] == 255, "blue backdrop");
        check(a->rgba[(12 * 380 + 12) * 4 + 1] == 255, "top-left coordinate convention");
        changed = true;
        scene.invalidate(1, {8, 8, 20, 15});
        auto b = renderer.render(scene.paint());
        check(b->rgba[(12 * 380 + 12) * 4] == 255, "scissored update");
        scene.invalidate();
        auto full = renderer.render(scene.paint());
        check(full->rgba == b->rgba, "partial and complete frames are identical");
        Widget pane{2, 0, Kind::Panel, {100, 48, 160, 110}};
        pane.translucent = true;
        pane.radius = 22;
        scene.put(pane);
        auto glass = renderer.render(scene.paint());
        check(glass->rgba != full->rgba, "optical pass");
        scene.invalidate();
        check(glass->rgba == renderer.render(scene.paint())->rgba, "partial backdrop agrees with full redraw");
        auto g = scene.glass();
        g.frost = 0;
        scene.set_glass(g);
        check(renderer.render(scene.paint())->rgba != glass->rgba, "adjustable frost");
        scene.put({3, 2, Kind::Label, {12, 20, 132, 32}, 0, "文字 / Test"});
        auto text = renderer.render(scene.paint(2), 2);
        check(text->width == 760 && text->height == 440, "2x scale");
        check(text->rgba[2] == 255, "new scale repaints the entire visible area");
        scene.resize(391, 203);
        auto odd = renderer.render(scene.paint());
        check(odd->rgba[2] == 255 && odd->rgba[4 * 391 + 2] == 255, "non-aligned readback stride");
        auto data = std::make_shared<Image>(23, 17);
        for (unsigned i = 0; i < data->rgba.size(); i += 4) {
            data->rgba[i + 1] = std::uint8_t(i / 4 / 23);
            data->rgba[i + 3] = 255;
        }
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, {0, 0, 1, 1});
            p.box({15.3f, 20.4f, 32, 27}, changed ? Color{1, 0, 0, .65f} : Color{0, 1, 0, .5f});
            p.glass({29, 26, 105, 90}, Color{0, 0, 0, .3f}, 10, Glass{});
            p.image({290, 10, 23, 17}, data, 1, Sampling::Nearest);
        };
        scene.put(w);
        scene.invalidate();
        auto patterned = renderer.render(scene.paint());
        for (unsigned row = 0; row < 17; row++)
            check(patterned->rgba[((row + 10) * 391 + 295) * 4 + 1] == row, "unaligned image upload");
        changed = false;
        scene.invalidate(1, {15.3f, 20.4f, 32, 27});
        auto short_redraw = renderer.render(scene.paint());
        scene.invalidate();
        check(short_redraw->rgba == renderer.render(scene.paint())->rgba, "custom lenses and fractional damage");
        scene.clear();
        const Affine turn{{0, 1}, {-1, 0}, {140, 90}};
        auto pt = turn.unmap(turn.map({20, 15}));
        check(pt.x == 20 && pt.y == 15, "hit testing through rotation");
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0));
            p.transformed_image({0, 0, 23, 17}, data, turn, {1, 1, 1, 1}, Sampling::Nearest);
            p.transformed_image(
                {0, 0, 23, 17}, data, {{1, 0}, {0, -1}, {80, 100}}, {1, 1, 1, 1}, Sampling::Nearest);
            p.line({3, 4}, {33, 34}, Color::rgb(0xff0000), 3);
        };
        scene.put(w);
        auto rotated = renderer.render(scene.paint());
        for (unsigned row = 0; row < 17; ++row) {
            check(rotated->rgba[(95 * 391 + 139 - row) * 4 + 1] == row, "rotated image pixels");
            check(rotated->rgba[((99 - row) * 391 + 85) * 4 + 1] == row, "mirrored image pixels");
        }
        check(rotated->rgba[(14 * 391 + 13) * 4] == 255, "diagonal line");
        scene.invalidate(1, {115, 85, 20, 28});
        check(renderer.render(scene.paint())->rgba == rotated->rgba, "rotated damage");
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0));
            const GlassCircle spots[] = {{{72, 50}, 20}, {{115, 50}, 20}, {{210, 50}, 20}};
            p.glass_circles(spots, 12, Color::rgb(0xff0000), Glass{});
        };
        scene.put(w);
        auto merged = renderer.render(scene.paint());
        check(merged->rgba[(50 * 391 + 93) * 4] > 0, "neighboring glass lenses form a neck");
        check(merged->rgba[(50 * 391 + 169) * 4] == 0, "separated glass preserves backdrop");
        scene.invalidate(1, {72, 44, 32, 16});
        check(renderer.render(scene.paint())->rgba == merged->rgba, "lens cluster damage");
        std::weak_ptr<const Image> stale = data;
        data.reset();
        scene.invalidate(1, {10, 10, 6, 6});
        renderer.render(scene.paint());
        check(stale.expired(), "a replaced image stayed pinned by redraws elsewhere in the window");
        auto mask = std::make_shared<Image>(20, 20);
        for (unsigned y = 0; y < 20; ++y)
            for (unsigned x = 0; x < 20; ++x)
                mask->rgba[(y * 20 + x) * 4 + 3] = (x >= 7 && x < 13 && y >= 7 && y < 13) ? 0 : 255;
        float phase = 0;
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0xff0000));
            p.mask_outline({10, 10, 60, 60}, mask, {}, phase);
        };
        scene.put(w);
        auto outlined = renderer.render(scene.paint());
        phase = 4;
        scene.invalidate(1, {10, 10, 60, 60});
        auto advanced = renderer.render(scene.paint());
        auto changed_at = [&](int x, int y) {
            auto off = (y * 391 + x) * 4 + 1;
            return outlined->rgba[off] != advanced->rgba[off];
        };
        check(changed_at(10, 18) && changed_at(30, 40) && !changed_at(40, 40) && !changed_at(20, 20),
              "animated silhouette follows the outer and inner mask boundaries");
        // The same band supplies the touch area, glass lens and filled
        // track. Include a turn across zero and a long reversed sweep.
        for (float sweep : {0.f, 1.81f, -4.73f, 2 * std::numbers::pi_v<float>}) {
            auto band = arc_band({123, 91}, 61, -.8f, sweep, 23);
            w.paint = [&](Painter& p, Rect r) {
                p.box(r, Color::rgb(0));
                p.shape(band, Color::rgb(0xffffff));
            };
            scene.put(w);
            auto track = renderer.render(scene.paint());
            for (int y = 0; y < 175; ++y)
                for (int x = 30; x < 213; ++x) {
                    auto d = band.depth({x + .5f, y + .5f});
                    if (std::abs(d) > .5f)
                        check((track->rgba[(y * 391 + x) * 4] > 127) == (d > 0),
                              "arc hit test and GPU pixels disagree");
                }
            w.paint = [&](Painter& p, Rect r) {
                p.box(r, Color::rgb(0));
                p.glass_shape(band, Color::rgb(0xf3feff, .8f), Glass{});
            };
            scene.put(w);
            auto band_lens = renderer.render(scene.paint());
            check(band_lens->rgba[(47 * 391 + 165) * 4] && !band_lens->rgba[(91 * 391 + 123) * 4],
                  "glass arc missed its start cap or filled the centre");
            scene.invalidate(1, {149, 40, 31, 42});
            check(band_lens->rgba == renderer.render(scene.paint())->rgba, "partial glass arc changed shape");
        }
        auto contact = droplet({52, 52}, 42, {10, 10, 310, 170}, {-19, -19}, 11);
        check(contact.contains({11, 31}) && contact.contains({31, 11}) && !contact.contains({10, 10}) &&
                  !contact.contains({8, 50}) && contact.circles[0].radius > 42,
              "wet corner did not flatten and compensate area");
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0));
            p.shape(contact, Color::rgb(0xffffff));
        };
        scene.put(w);
        auto drop = renderer.render(scene.paint());
        for (int y = 0; y < 99; ++y)
            for (int x = 0; x < 99; ++x) {
                auto depth = contact.depth({float(x) + .5f, float(y) + .5f});
                if (std::abs(depth) > .5f)
                    check((drop->rgba[(y * 391 + x) * 4] > 127) == (depth > 0),
                          "GPU contour and touch shape disagree");
            }
        w.paint = [&](Painter& p, Rect r) {
            p.box(r, Color::rgb(0));
            p.glass_shape(contact, Color::rgb(0xefffff, .8f), Glass{});
        };
        scene.put(w);
        auto lens = renderer.render(scene.paint());
        check(lens->rgba[(33 * 391 + 11) * 4] && !lens->rgba[(33 * 391 + 8) * 4],
              "glass surface spilled through wall");
        for (auto force : {Point{}, Point{.29f, 0}, Point{-.19f, .23f}}) {
            for (auto center : {Point{155, 35}, Point{35, 35}, Point{284, 147}, Point{158, 86}, Point{166, -28}}) {
                Contour fluid;
                fluid.walls = {10, 10, 310, 170};
                fluid.add({center, 42, 1});
                const float sx = center.x < 52 || center.x > 278 ? 43.f : 0.f;
                const float sy = center.y < 52 || center.y > 138 ? (center.y < 0 ? 12.f : 42.f) : 0.f;
                fluid.contact = LiquidContact{{sx, sy}, force};
                fluid.curvature = std::min({sx, sy, 15.f});
                if (center == Point{155, 35} && force == Point{}) {
                    check(fluid.contains({222, 10.5f}) && !fluid.contains({222, 19}) && !fluid.contains({245, 10}),
                          "contact did not taper into the wall");
                }
                w.paint = [&](Painter& painter, Rect b) {
                    painter.box(b, Color::rgb(0));
                    painter.shape(fluid, Color::rgb(0xffffff));
                };
                scene.put(w);
                auto shape = renderer.render(scene.paint());
                auto bounds = fluid.bounds();
                for (int y = 0; y < 195; ++y)
                    for (int x = 0; x < 348; ++x) {
                        Point at{x + .5f, y + .5f};
                        auto depth = fluid.depth(at);
                        check(depth <= 0 || bounds.contains(at), "fluid contact outside hit bounds");
                        if (std::abs(depth) > .51f)
                            check((shape->rgba[(y * 391 + x) * 4] > 127) == (depth > 0),
                                  "compressed drop hit test disagrees with GPU");
                    }
                w.paint = [&](Painter& painter, Rect b) {
                    painter.box(b, Color::rgb(0));
                    painter.glass_shape(fluid, Color::rgb(0xefffff, .85f), Glass{});
                };
                scene.put(w);
                auto optical = renderer.render(scene.paint());
                for (int y = 0; y < 195; y += 2)
                    for (int x = 0; x < 348; x += 2) {
                        const auto d = fluid.depth({x + .5f, y + .5f});
                        if (std::abs(d) > .51f)
                            check((optical->rgba[(y * 391 + x) * 4] > 102) == (d > 0),
                                  "wet glass footprint diverged from the hit contour");
                    }
                scene.invalidate(1, {120, 10, 97, 61});
                check(renderer.render(scene.paint())->rgba == optical->rgba, "wet rim moved during partial repaint");
                // The paint callback borrows this iteration's contour.
                w.paint = {};
                scene.put(w);
            }
        }
#if defined(__APPLE__) && !defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
        if (argc == 1)
            compare_interactive(renderer);
#endif
        Scene palette;
        palette.resize(107, 79, 505);
        Widget panel{812, 0, Kind::Panel, {0, 0, 107, 79}};
        panel.surface = 505;
        panel.radius = 14;
        panel.translucent = true;
        palette.put(panel);
        auto alpha = renderer.render(palette.paint(1, 505, true));
        const auto inside = (26 * 107 + 21) * 4 + 3;
        check(alpha->rgba[3] == 0 && alpha->rgba[inside] > 0 && alpha->rgba[inside] < 255,
              "detached panel lost its background alpha or rounded corners");
        palette.invalidate(812, {18, 18, 42, 42});
        check(renderer.render(palette.paint(1, 505, true))->rgba == alpha->rgba, "partial changes accumulated opacity");
        // A restored palette can be expressed as pixels * (1 / DPI), while
        // snapping a dirty rectangle computes pixels / DPI. Those differ by
        // one float step on 150% displays, even for identical physical sizes.
        for (const bool clear : {true, false}) {
            for (const auto [width, dpi] : {std::pair{514, 1.5f}, {516, 1.25f}, {520, 1.5f}}) {
                palette.resize(width * (1.f / dpi), 211 * (1.f / dpi), 505);
                auto first = palette.paint(dpi, 505, clear);
                auto pixels = renderer.render(first, dpi);
                check(pixels->width == unsigned(width) && pixels->height == 211, "fractional DPI palette extent");
                palette.invalidate(812, {18, 18, 42, 42});
                auto next = palette.paint(dpi, 505, clear);
                if (!clear)
                    check(next.damage.size() == 1 && next.damage.front() != next.viewport,
                          "stable opaque panels stopped using partial refresh");
                check(renderer.render(next, dpi)->rgba == pixels->rgba, "fractional DPI panel refresh");
            }
        }
        std::cout << renderer.driver() << " pipeline and readback passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

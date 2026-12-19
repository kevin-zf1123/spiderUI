#include "../src/internal.hpp"
#ifdef SPIDERUI_METAL_BENCH
#include "../src/present_apple.hpp"
#include <semaphore>
#endif
#include <spiderui/floating.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

using namespace spiderui;
namespace {
using Clock=std::chrono::steady_clock;
double ms(Clock::time_point start,Clock::time_point stop) {
    return std::chrono::duration<double,std::milli>(stop-start).count();
}
struct Profile {
    std::vector<double> layout,submit,complete,gpu;
    static void report(const char* phase,std::vector<double>& values) {
        std::ranges::sort(values);
        auto p=[&](double fraction){return values[std::size_t(fraction*(values.size()-1))];};
        std::printf("  %-9s median %.4f  p95 %.4f  max %.4f ms\n",phase,p(.5),p(.95),values.back());
    }
};
#ifdef SPIDERUI_METAL_BENCH
struct Native {
    std::binary_semaphore signal{0};
    std::unique_ptr<SDL_Window,decltype(&SDL_DestroyWindow)> window{
        SDL_CreateWindow("Compositor",320,200,SDL_WINDOW_HIDDEN|SDL_WINDOW_METAL),SDL_DestroyWindow};
    std::unique_ptr<detail::MetalPresenter> renderer;
    Native() {
        if(!window)detail::fail("Create benchmark surface");
        renderer=detail::make_presenter(window.get(),true,[this]{signal.release();});
    }
    void submit(Frame frame){renderer->submit(std::move(frame),false);}
    double wait() {
        if(!signal.try_acquire_for(std::chrono::seconds(10)))throw std::runtime_error("Metal completion timed out");
        auto result=renderer->poll();
        if(!result || !result->displayed)throw std::runtime_error("Missing Metal submission");
        return result->gpu_ms;
    }
};
#endif
Picture grid(int width=1024,int height=1024) {
    auto image=std::make_shared<Image>(width,height);
    for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
        auto* p=image->rgba.data()+(y*width+x)*4;
        const auto dark=(x%31<2 || y%27<2);
        p[0]=dark?45:x%256;
        p[1]=dark?53:y%256;
        p[2]=dark?68:235;
        p[3]=255;
    }
    return image;
}
void layout(int frames) {
    Scene s;
    s.resize(1920,1080);
    for(unsigned i=0;i<24;++i) {
        s.put({i+1,0,Kind::Group,{float(i%8)*235,350.f*(i/8),226,344}});
        for(unsigned j=0;j<28;++j) s.put({100+28*i+j,i+1,Kind::Label,
            {float(j%2)*110,float(j/2)*24,108,22},0,"Brush"});
    }
    std::vector<double> costs;
    for(int n=-8;n<frames;++n) {
        auto start=Clock::now();
        s.set_bounds(8,{1650.f+float(n%6),0,215,345});
        auto frame=s.paint();
        if(frame.draws.empty())throw std::logic_error("Missing layout damage");
        if(n>=0)costs.push_back(ms(start,Clock::now()));
    }
    Profile::report("Layout696",costs);
}
struct Workload {
    const char* name;
    bool glass{true};
    bool damage{}, animated{}, pan{};
    unsigned panels{8};
    int batch{1};
};
template<class Queue>
void run(Queue& renderer,const Picture& grid,int frames,int scale,Glass material,Workload test) {
    const auto [name,glass,damage,animated,pan,panels,batch]=test;
    Scene scene;
    scene.resize(1920,1080);
    scene.set_glass(material);
    Widget canvas{1,0,Kind::Canvas,scene.viewport()};
    int sample=0;
    canvas.paint=[&](Painter& p,Rect area) {
        if(pan) {
            Rect paper{-float(sample%64),0,area.w+64,area.h};
            if(grid->width>1920) {
                const auto h=3.f+1.f/p.scale();
                p.box({paper.x,paper.h+3-h,paper.w,h},{0,0,0,.18f});
            }
            p.image(paper,grid);
        } else p.image(area,grid);
        if(animated)p.box({38.f+float(sample%64),53,60,142},Color::rgb(0x9e4026),10);
        p.box({720.f+float(sample%170),406,34,25},Color::rgb(0x203052),12);
    };
    scene.put(std::move(canvas));
    for(unsigned i=0;i<panels;++i) {
        const float x=i%2?1668.f:20.f, y=18+262.f*(i/2);
        Widget pane{10+i,0,Kind::Panel,{x,y,232,244},1};
        pane.radius=19;
        pane.translucent=glass;
        scene.put(std::move(pane));
        for(unsigned j=0;j<9;++j) {
            Widget key{20+i*9+j,10+i,Kind::Button,{8.f,6.f+26*j,216.f,24.f},2};
            key.text="Frame "+std::to_string(1+i*9+j);
            key.selected=j==2;
            key.plain=true;
            scene.put(std::move(key));
        }
    }
    Profile stats;
    std::size_t draws=0;
    double cold=0;
    Clock::time_point group_start;
    int submitted=0;
    for(int i=-12;i<frames;++i) {
        sample=i+12;
        auto t=Clock::now();
        if(damage && sample)scene.invalidate(1,{712,396,225,48});
        else scene.invalidate();
        auto frame=scene.paint(float(scale));
        auto layout=Clock::now();
        if(frame.draws.empty())throw std::logic_error("Empty benchmark workload");
        draws=frame.draws.size();
        if constexpr (std::is_same_v<Queue,detail::Renderer>)
            renderer.draw(frame,float(scale),nullptr,false);
        else renderer.submit(std::move(frame));
        auto submit=Clock::now();
        if(i>=0) {
            stats.layout.push_back(ms(t,layout));
            stats.submit.push_back(ms(layout,submit));
        }
        // Queued samples measure throughput in ms/frame, not latency.
        // Keep warm-up separate and drain the final partial group too.
        if constexpr (std::is_same_v<Queue,detail::Renderer>) {
            if(i>=0 && batch>1) {
                if(!submitted)group_start=t;
                if(++submitted<batch && i+1<frames)continue;
            }
            if(!SDL_WaitForGPUIdle(renderer.device()))detail::fail("Complete compositor sample");
        } else {
            const auto gpu=renderer.wait();
            if(i>=0)stats.gpu.push_back(gpu);
        }
        auto done=Clock::now();
        if(!sample)cold=ms(t,done);
        if(i<0)continue;
        stats.complete.push_back(submitted?ms(group_start,done)/submitted:ms(t,done));
        submitted=0;
    }
    std::printf("%s %dx%d %zu draws %d frames cold %.4f ms\n",name,1920*scale,1080*scale,draws,frames,cold);
    Profile::report("Scene",stats.layout);
    Profile::report("Submit",stats.submit);
    if(!stats.gpu.empty())Profile::report("GPU",stats.gpu);
    Profile::report(batch>1?"Group/frm":"Complete",stats.complete);
}
}
int main(int argc,char** argv) try {
    const int frames=argc>1?std::atoi(argv[1]):120;
    const int scale=argc>2?std::atoi(argv[2]):1;
    const unsigned bands=argc>4?unsigned(std::atoi(argv[4])):3;
    if(frames<1 || frames>100000 || scale<1 || scale>2 || (bands!=3 && bands!=5 && bands!=15))return 2;
    if(argc>6 || (argc>5 && std::string_view(argv[5])!="passes" && std::string_view(argv[5])!="queued"))return 2;
    detail::Video video;
    auto suite=[&](auto& renderer) {
        layout(frames);
        auto image=grid();
        std::printf("D65 %u bands\n",bands);
        Glass material;
        material.wavelengths=bands;
        const std::string_view mode=argc>5?argv[5]:"";
        auto wide=material;
        wide.bevel=16;
        wide.frost=2.5f;
        wide.dispersion=.128f;
        wide.caustic=0;
        if(mode=="queued") {
            if constexpr (std::is_same_v<decltype(renderer),detail::Renderer&>) {
                std::puts("Four submissions per drain, average ms/frame in each group");
                run(renderer,image,frames,scale,material,{.name="queued canvas pan",.pan=true,.batch=4});
                auto large=grid(3840,2160);
                run(renderer,large,frames,scale,material,{.name="queued 4K drawing",.pan=true,.batch=4});
                run(renderer,large,frames,scale,wide,{.name="queued 4K drawing with 16 pt rims",.pan=true,.batch=4});
                return;
            } else throw std::invalid_argument("Use an SDL GPU backend for queued submissions");
        }
        run(renderer,image,frames,scale,material,{.name="opaque",.glass=false});
        run(renderer,image,frames,scale,material,{"glass"});
        run(renderer,image,frames,scale,material,{.name="moving backdrop",.animated=true});
        run(renderer,image,frames,scale,material,{.name="full canvas pan",.pan=true});
        run(renderer,image,frames,scale,material,{.name="pen damage",.damage=true});
        if(mode=="passes") {
            auto clear=material,achromatic=material,single=material;
            clear.frost=0;
            achromatic.dispersion=0;
            single.samples=1;
            run(renderer,image,frames,scale,material,{.name="pan without controls",.glass=false,.pan=true,.panels=0});
            run(renderer,image,frames,scale,material,{.name="pan with opaque controls",.glass=false,.pan=true});
            run(renderer,image,frames,scale,clear,{.name="pan with clear controls",.pan=true});
            run(renderer,image,frames,scale,achromatic,{.name="pan without dispersion",.pan=true});
            run(renderer,image,frames,scale,single,{.name="pan with one spatial tap",.pan=true});
            auto large=grid(3840,2160);
            run(renderer,large,frames,scale,material,{.name="4K drawing without controls",.glass=false,.pan=true,.panels=0});
            run(renderer,large,frames,scale,material,{.name="4K drawing under frosted panels",.pan=true});
            run(renderer,large,frames,scale,wide,{.name="4K drawing with 16 pt rims",.pan=true});
        }
    };
#ifdef SPIDERUI_METAL_BENCH
    if(argc>3 && std::string_view(argv[3])=="native") {
        std::puts("Metal native, hidden surface");
        Native renderer;
        suite(renderer);
        return 0;
    }
#endif
    detail::Renderer renderer(Backend{},argc>3 && std::string_view(argv[3])=="low-power");
    std::printf("%s",SDL_GetGPUDeviceDriver(renderer.device()));
#if SDL_VERSION_ATLEAST(3,4,0)
    auto props=SDL_GetGPUDeviceProperties(renderer.device());
    std::printf(" %s",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,""));
#endif
    std::puts("");
    suite(renderer);
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}

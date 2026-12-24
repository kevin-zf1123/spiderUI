#include "present_apple.hpp"
#include "draw_common.hpp"
#include "backdrop.hpp"
#include "ui_vert.hpp"
#include "ui_frag.hpp"
#include "ui_paint.hpp"
#import <Metal/Metal.h>
#import <dispatch/dispatch.h>
#import <QuartzCore/CAMetalLayer.h>
#include <algorithm>
#include <condition_variable>
#include <map>
#include <mutex>
#include <pthread/qos.h>
#include <thread>
#include <utility>

namespace spiderui::detail {
namespace {
using Tex = id<MTLTexture>;
using Clock = std::chrono::steady_clock;
void check(bool ok, const char* operation, NSError* err = nil) {
    if (!ok)
        throw std::runtime_error(std::string(operation) +
                                 (err ? " — " + std::string(err.localizedDescription.UTF8String) : ""));
}
struct Entry {
    Tex texture;
    bool used{}, retained{};
    std::uint64_t cost() const { return texture.allocatedSize; }
};
struct Profile {
    Glass material;
    float scale{}, reach{};
    Entry data;
};
struct View {
    SDL_MetalView handle{};
    explicit View(SDL_Window* window) : handle(SDL_Metal_CreateView(window)) {
        if (!handle)
            fail("Create Metal view");
    }
    ~View() { SDL_Metal_DestroyView(handle); }
};

class Presenter final : public MetalPresenter {
    View view_;
    CAMetalLayer* layer_;
    id<MTLDevice> device_;
    id<MTLCommandQueue> queue_;
    id<MTLRenderPipelineState> normal_, paint_, multiply_;
    id<MTLSamplerState> nearest_, linear_;
    Tex target_, backdrop_, filtered_, white_, composition_;
    ImageBlurCache<Tex> image_cache_;
    Backdrops backdrops_;
    DisplayList display_list_;
    std::map<Picture, Entry> images_;
    std::map<const ImageKernel*, id<MTLComputePipelineState>> kernels_;
    std::array<Tex, ImagePlan::max_slots> scratch_{};
    LabelCache<Entry> labels_;
    std::vector<Profile> lenses_;
    std::function<void()> wake_;
    bool hidden_;
    std::atomic_bool available_{true};
    std::atomic<unsigned> ink_in_flight_{};
    // A drawable replay on macOS can occupy one command until the next
    // refresh. Leave room for both the current and the next ink patch.
    // UIKit normally presents its patches directly and needs just two.
#ifdef SPIDERUI_COCOA
    static constexpr unsigned ink_limit = 3;
#else
    static constexpr unsigned ink_limit = 2;
#endif
    std::mutex lock_;
    std::condition_variable cv_, drawable_cv_;
    struct Job {
        Frame frame;
        bool capture{};
        id<CAMetalDrawable> drawable{};
        double wait{};
        bool stage{}, replay{};
    };
    bool acquire_{};
    id<CAMetalDrawable> drawable_{};
    double waited_{};
    std::optional<Job> job_;
    std::optional<PresentedFrame> done_;
    std::exception_ptr error_;
    dispatch_group_t submissions_=dispatch_group_create();
    std::jthread thread_, acquisition_;
    static constexpr auto format = MTLPixelFormatBGRA8Unorm;
    id<MTLFunction> shader(const char* text) {
        NSError* error = nil;
        auto library = [device_ newLibraryWithSource:[NSString stringWithUTF8String:text] options:nil error:&error];
        check(library != nil, "Compile UI shader", error);
        auto fn = [library newFunctionWithName:@"main0"];
        check(fn != nil, "Load UI shader");
        return fn;
    }
    id<MTLRenderPipelineState> pipeline(id<MTLFunction> vert, id<MTLFunction> frag, bool multiply) {
        auto p = [MTLRenderPipelineDescriptor new];
        p.vertexFunction = vert;
        p.fragmentFunction = frag;
        auto out = p.colorAttachments[0];
        out.pixelFormat = format;
        out.blendingEnabled = YES;
        out.sourceRGBBlendFactor = multiply ? MTLBlendFactorDestinationColor : MTLBlendFactorSourceAlpha;
        out.destinationRGBBlendFactor = multiply ? MTLBlendFactorZero : MTLBlendFactorOneMinusSourceAlpha;
        out.sourceAlphaBlendFactor = MTLBlendFactorOne;
        out.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        NSError* error = nil;
        auto result = [device_ newRenderPipelineStateWithDescriptor:p error:&error];
        check(result != nil, "Create UI render pipeline", error);
        return result;
    }
    id<MTLSamplerState> sampler(MTLSamplerMinMagFilter filter) {
        auto s = [MTLSamplerDescriptor new];
        s.minFilter = filter;
        s.magFilter = filter;
        auto result = [device_ newSamplerStateWithDescriptor:s];
        check(result != nil, "Create sampler");
        return result;
    }
    Tex texture(NSUInteger w, NSUInteger h, MTLPixelFormat fmt, MTLTextureUsage usage, bool upload = false) {
        auto d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt width:w height:h mipmapped:NO];
        d.usage = usage;
#ifdef SPIDERUI_UIKIT
        d.storageMode = upload ? MTLStorageModeShared : MTLStorageModePrivate;
#else
        d.storageMode = upload ? (device_.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged)
                               : MTLStorageModePrivate;
#endif
        auto result = [device_ newTextureWithDescriptor:d];
        check(result != nil, "Create Metal texture");
        return result;
    }
    Tex upload(NSUInteger w, NSUInteger h, const void* data, bool optical = false) {
        auto t = texture(
            w, h, optical ? MTLPixelFormatRGBA32Float : MTLPixelFormatRGBA8Unorm, MTLTextureUsageShaderRead, true);
        [t replaceRegion:MTLRegionMake2D(0, 0, w, h)
             mipmapLevel:0
               withBytes:data
             bytesPerRow:w * (optical ? 16 : 4)];
        return t;
    }
    id<MTLComputePipelineState> kernel(const ImageKernel* k) {
        if (auto it = kernels_.find(k); it != kernels_.end())
            return it->second;
        auto text = [[NSString alloc] initWithBytes:k->code
                                             length:k->bytes - (static_cast<const char*>(k->code)[k->bytes - 1] == 0)
                                           encoding:NSUTF8StringEncoding];
        NSError* error = nil;
        auto library = [device_ newLibraryWithSource:text options:nil error:&error];
        auto entry = [library newFunctionWithName:@"main0"];
        id<MTLComputePipelineState> pipeline =
            entry ? [device_ newComputePipelineStateWithFunction:entry error:&error] : nil;
        if (!pipeline)
            NSLog(@"Image kernel: %@", error);
        return kernels_.emplace(k, pipeline).first->second;
    }
    void computed(id<MTLCommandBuffer> cmd, const Picture& pic) {
        const auto& plan = *pic->compute;
        auto& entry = images_[pic];
        std::array<Tex, ImagePlan::max_slots> slots{};
        for (std::size_t i = 0; i < plan.inputs.size(); ++i) {
            const auto& input = plan.inputs[i];
            if (input->compute)
                computed(cmd, input);
            slots[i] = picture(input, images_[input]);
        }
        if (entry.texture)
            return;
        const auto w = pic->width, h = pic->height;
        for (const auto& step : plan.steps)
            if (!kernel(step.kernel)) {
                check(bool(plan.fallback), "Compile image kernel");
                std::vector<std::uint8_t> data(std::size_t(w) * h * 4);
                plan.fallback(data);
                entry.texture = upload(w, h, data.data());
                return;
            }
        for (const auto& step : plan.steps) {
            auto* k = step.kernel;
            auto& destination = &step == &plan.steps.back() ? entry.texture : scratch_[step.output];
            if (!destination || destination.width != w || destination.height != h)
                destination =
                    texture(w, h, MTLPixelFormatRGBA8Unorm, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite);
            auto pass = [cmd computeCommandEncoder];
            check(pass != nil, "Begin image kernel");
            [pass setComputePipelineState:kernel(k)];
            [pass setBytes:step.uniforms.data() length:step.uniforms.size() * 4 atIndex:0];
            [pass setTexture:slots[step.source] atIndex:0];
            [pass setTexture:slots[step.base] atIndex:1];
            [pass setTexture:slots[step.mask] atIndex:2];
            [pass setTexture:destination atIndex:3];
            [pass setSamplerState:nearest_ atIndex:0];
            [pass setSamplerState:nearest_ atIndex:1];
            [pass setSamplerState:nearest_ atIndex:2];
            const auto sx = k->group_x * step.span_x, sy = k->group_y * step.span_y;
            [pass dispatchThreadgroups:MTLSizeMake(1 + (w - 1) / sx, 1 + (h - 1) / sy, 1)
                 threadsPerThreadgroup:MTLSizeMake(k->group_x, k->group_y, 1)];
            [pass endEncoding];
            slots[step.output] = destination;
        }
    }
    Tex picture(const Picture& p, Entry& entry) {
        if (p && p->compute) {
            check(entry.texture != nil, "Missing computed picture");
            entry.used = true;
            return entry.texture;
        }
        check(p && p->width && p->height && std::uint64_t(p->width) * p->height <= p->rgba.size() / 4,
              "Invalid image");
        if (!entry.texture)
            entry.texture = upload(p->width, p->height, p->rgba.data());
        entry.used = true;
        return entry.texture;
    }
    const Profile& lens(const Glass& g, float scale) {
        for (auto& p : lenses_)
            if (p.material == g && p.scale == scale) {
                p.data.used = true;
                return p;
            }
        auto optics = bake(g, scale);
        auto t = upload(optics.columns(), optics.rows, optics.samples.data(), true);
        lenses_.push_back({g, scale, optics.reach, {t, true}});
        return lenses_.back();
    }
    void filter(id<MTLCommandBuffer> cmd,Tex input,Tex output,const ShaderArguments& args,
                std::span<const BackdropArea> areas,bool vertical) {
        auto rp=[MTLRenderPassDescriptor renderPassDescriptor];
        auto attachment=rp.colorAttachments[0];
        attachment.texture=output;
        attachment.loadAction=MTLLoadActionDontCare;
        attachment.storeAction=MTLStoreActionStore;
        auto blur=[cmd renderCommandEncoderWithDescriptor:rp];
        check(blur!=nil,"Begin frosted backdrop");
        [blur setRenderPipelineState:paint_];
        [blur setFragmentTexture:input atIndex:0];
        [blur setFragmentSamplerState:linear_ atIndex:0];
        [blur setFragmentTexture:white_ atIndex:1];
        [blur setFragmentSamplerState:linear_ atIndex:1];
        [blur setVertexBytes:args.geometry.data() length:sizeof(args.geometry) atIndex:0];
        [blur setFragmentBytes:&args.fragment length:sizeof(args.fragment) atIndex:0];
        if(areas.empty())[blur drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
        for(const auto& part:areas) {
            const auto first=vertical?part.y:part.first_row;
            const auto last=vertical?part.bottom:part.last_row;
            [blur setScissorRect:MTLScissorRect{part.x,first,part.right-part.x,last-first}];
            [blur drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
        }
        [blur endEncoding];
    }
    Tex blur_source(id<MTLCommandBuffer> cmd,const ImageBlur& blur,const Picture& pic) {
        const auto usage=MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
        auto scratch=texture(blur.width,blur.height,format,usage);
        auto result=texture(blur.width,blur.height,format,usage);
        filter(cmd,picture(pic,images_[pic]),scratch,image_blur_arguments(blur,false),{},false);
        filter(cmd,scratch,result,image_blur_arguments(blur,true),{},true);
        return result;
    }
    void encode(id<MTLCommandBuffer> cmd, const Frame& frame, unsigned w, unsigned h) {
        const auto scale = frame.scale;
        bool clear = !target_ || w != target_.width || h != target_.height;
        if (clear) {
            check(frame.damage.size() == 1 && frame.damage.front() == frame.viewport,
                  "Resize requires a complete frame");
            labels_.clear();
            target_ = texture(w, h, format, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
            composition_ = nil;
            backdrop_ = nil;
            filtered_=nil;
            backdrops_.reset();
        }
        const bool background=clear_background(frame);
        const auto& output = display_list_.output();
        if (!output.empty() && !composition_)
            composition_ = texture(w, h, format, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
        auto surface = output.empty() ? target_ : composition_;
        clear |= frame.transparent || background || !output.empty();
        if (!white_) {
            const std::uint32_t white = UINT32_MAX;
            white_ = upload(1, 1, &white);
        }
        bool computing = false;
        for (const auto& d : frame.draws) {
            if (d.image && d.image->compute) {
                computing = true;
                computed(cmd, d.image);
            }
            if (d.color_cube && d.color_cube->compute) {
                computing = true;
                computed(cmd, d.color_cube);
            }
        }
        if (!computing)
            scratch_ = {};
        labels_.prepare(frame,[&](Entry& target,const Picture& pixels){picture(pixels,target);});
        id<MTLRenderCommandEncoder> pass = nil;
        auto begin = [&] {
            auto rp = [MTLRenderPassDescriptor renderPassDescriptor];
            auto color = rp.colorAttachments[0];
            color.texture = surface;
            color.loadAction = clear ? MTLLoadActionClear : MTLLoadActionLoad;
            color.storeAction = MTLStoreActionStore;
            if(clear && background) {
                const auto c=frame.draws.front().fill;
                color.clearColor=MTLClearColorMake(c.r,c.g,c.b,1);
            } else color.clearColor=MTLClearColorMake(0,0,0,0);
            pass = [cmd renderCommandEncoderWithDescriptor:rp];
            check(pass != nil, "Begin UI render pass");
            clear = false;
        };
        backdrops_.prepare(frame,w,h,[&](std::size_t,const Draw& d){return lens(d.glass,scale).reach;});
        image_cache_.prepare(frame,backdrops_.image_blurs(),[&](const ImageBlur& blur,const Picture& pic) {
            return blur_source(cmd,blur,pic);
        });
        if (clear)begin();
        for (std::size_t i=background?1:0;i<frame.draws.size();++i) {
            const auto& d=frame.draws[i];
            auto r = d.rect;
            auto clip = d.clip.clipped(frame.viewport);
            if (clip.empty() || r.empty())
                continue;
            const auto l = unsigned(std::max(0., std::floor(double(clip.x) * scale)));
            const auto top = unsigned(std::max(0., std::floor(double(clip.y) * scale)));
            const auto right = std::min(w, unsigned(std::ceil((clip.x + clip.w) * scale)));
            const auto bottom = std::min(h, unsigned(std::ceil((clip.y + clip.h) * scale)));
            if (l >= right || top >= bottom)
                continue;
            Tex src = white_, optical = white_;
            if (d.kind == Primitive::Image || d.kind == Primitive::MaskOutline || d.kind == Primitive::Multiply)
                src = picture(d.image, images_[d.image]);
            if (d.color_cube)
                optical = picture(d.color_cube, images_[d.color_cube]);
            if (d.kind == Primitive::Text) {
                auto& cached = labels_[{d.text, d.font_size * scale}];
                if (!cached.texture)
                    picture(raster_text(d.text, d.font_size * scale), cached);
                src = cached.texture;
                cached.used = true;
                position_label(d, r, float(src.width), float(src.height), scale);
            }
            if (d.kind == Primitive::Glass) {
                auto& material = lens(d.glass, scale);
                optical = material.data.texture;
                if (d.glass_base.a != 1 && backdrops_.needs_capture()) {
                    const auto usage=MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
                    if (!backdrop_)backdrop_=texture(w,h,format,usage);
                    src=backdrop_;
                    if(const auto* batch=backdrops_.next(i)) {
                        [pass endEncoding];
                        pass=nil;
                        if (d.glass.frost>0) {
                            if (!filtered_)filtered_=texture(w,h,format,usage);
                            filter(cmd, surface, filtered_, frost_arguments(d, frame, false), batch->areas, false);
                            filter(cmd,filtered_,backdrop_,frost_arguments(d,frame,true),batch->areas,true);
                        } else {
                            auto blit=[cmd blitCommandEncoder];
                            check(blit!=nil,"Begin glass copy");
                            for(const auto& part:batch->areas) {
                                auto origin=MTLOriginMake(part.x,part.y,0);
                                [blit copyFromTexture:surface
                                          sourceSlice:0
                                          sourceLevel:0
                                         sourceOrigin:origin
                                           sourceSize:MTLSizeMake(part.right - part.x, part.bottom - part.y, 1)
                                            toTexture:src
                                     destinationSlice:0
                                     destinationLevel:0
                                    destinationOrigin:origin];
                            }
                            [blit endEncoding];
                        }
                    }
                }
            }
            auto map=backdrops_.underlay(i);
            if(map.deferred) {
                [pass endEncoding];
                pass=nil;
                src=blur_source(cmd,backdrops_.deferred(map.deferred),frame.draws[map.image].image);
            } else if(map)src=map.filtered?image_cache_[map.filtered]:images_.at(frame.draws[map.image].image).texture;
            if (!pass)
                begin();
            [pass setRenderPipelineState:d.kind==Primitive::Multiply ? multiply_ : optical_pipeline(d) ? normal_ : paint_];
            [pass setScissorRect:MTLScissorRect{l, top, right - l, bottom - top}];
            [pass setFragmentTexture:src atIndex:0];
            [pass setFragmentTexture:optical atIndex:1];
            [pass setFragmentSamplerState:d.sampling == Sampling::Nearest ? nearest_ : linear_ atIndex:0];
            [pass setFragmentSamplerState:d.color_cube ? linear_ : nearest_ atIndex:1];
            auto args = shader_arguments(d, r, frame);
            if(map)sample_original(args.fragment,map);
            [pass setVertexBytes:args.geometry.data() length:sizeof(args.geometry) atIndex:0];
            [pass setFragmentBytes:&args.fragment length:sizeof(args.fragment) atIndex:0];
            [pass drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:d.vertices()];
        }
        [pass endEncoding];
        if (!output.empty()) {
            auto blit = [cmd blitCommandEncoder];
            check(blit != nil, "Publish optical damage");
            for (auto r : output) {
                const auto x = std::min(w, unsigned(std::round(r.x * scale)));
                const auto y = std::min(h, unsigned(std::round(r.y * scale)));
                const auto right = std::min(w, unsigned(std::round((r.x + r.w) * scale)));
                const auto bottom = std::min(h, unsigned(std::round((r.y + r.h) * scale)));
                if (x >= right || y >= bottom)
                    continue;
                auto origin = MTLOriginMake(x, y, 0);
                [blit copyFromTexture:surface
                          sourceSlice:0
                          sourceLevel:0
                         sourceOrigin:origin
                           sourceSize:MTLSizeMake(right - x, bottom - y, 1)
                            toTexture:target_
                     destinationSlice:0
                     destinationLevel:0
                    destinationOrigin:origin];
            }
            [blit endEncoding];
        }
        retire_textures(frame,images_,labels_,lenses_,[](auto& profile)->auto&{return profile.data;});
    }
    std::optional<PresentedFrame> draw(Job job) {
        PresentedFrame result;
        auto& frame = job.frame;
        unsigned w = unsigned(std::round(frame.viewport.w * frame.scale)),
                 h = unsigned(std::round(frame.viewport.h * frame.scale));
        check(w && h, "Invalid Metal surface size");
        auto cmd = [queue_ commandBuffer];
        check(cmd != nil, "Acquire Metal command buffer");
        if (job.replay) {
            check(target_ && target_.width == w && target_.height == h && !job.capture, "Stale Metal presentation");
        } else
            encode(cmd, display_list_.refine(frame, true), w, h);
        id<MTLBuffer> read = nil;
        NSUInteger pitch = 0;
        if (job.capture) {
            const auto alignment = [device_ minimumLinearTextureAlignmentForPixelFormat:format];
            pitch = (4ull * w + alignment - 1) / alignment * alignment;
            read = [device_ newBufferWithLength:pitch * h options:MTLResourceStorageModeShared];
            check(read != nil, "Create readback");
            auto blit = [cmd blitCommandEncoder];
            check(blit != nil, "Begin readback");
            [blit copyFromTexture:target_
                             sourceSlice:0
                             sourceLevel:0
                            sourceOrigin:MTLOriginMake(0, 0, 0)
                              sourceSize:MTLSizeMake(w, h, 1)
                                toBuffer:read
                       destinationOffset:0
                  destinationBytesPerRow:pitch
                destinationBytesPerImage:pitch * h];
            [blit endEncoding];
        }
        result.displayed = hidden_;
        result.staged = !hidden_ && job.stage && !job.drawable;
        if (!hidden_ && !result.staged) {
            const auto start = Clock::now();
            auto drawable = job.drawable ? job.drawable : [layer_ nextDrawable];
            result.drawable_ms = job.wait + std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            if (drawable && drawable.texture.width == w && drawable.texture.height == h) {
                auto copy = [cmd blitCommandEncoder];
                check(copy != nil, "Begin presentation");
                [copy copyFromTexture:target_ toTexture:drawable.texture];
                [copy endEncoding];
                [cmd presentDrawable:drawable];
                result.displayed=true;
            }
        }
        auto submitted = std::exchange(frame.on_submit, {});
        if (!read && (job.stage || job.replay)) {
            // Commands on this queue use the same private render target in
            // order. Release the CPU mailbox at commit so the next pen point
            // can be encoded while its predecessor is still rasterizing.
            // Uploaded textures are immutable. The bound includes blit-only replays.
            dispatch_group_enter(submissions_);
            ++ink_in_flight_;
            [cmd addCompletedHandler:^(id<MTLCommandBuffer> completed) {
              @autoreleasepool {
                  if (completed.status == MTLCommandBufferStatusError) {
                      try {
                          check(false, "Metal ink", completed.error);
                      } catch (...) {
                          std::lock_guard guard(lock_);
                          error_ = std::current_exception();
                      }
                  }
                  if (ink_in_flight_.fetch_sub(1) == ink_limit || completed.status == MTLCommandBufferStatusError)
                      wake_();
                  dispatch_group_leave(submissions_);
              }
            }];
            [cmd commit];
            if (submitted)
                submitted();
            result.frame = std::move(frame);
            return result;
        }
        if(!read) {
            // Let the command queue signal completion. No worker or input
            // thread waits on the GPU during an ordinary redraw. The mailbox
            // still owns at most one frame and coalesces new input in Scene.
            result.frame=std::move(frame);
            auto pending=std::make_shared<PresentedFrame>(std::move(result));
            dispatch_group_enter(submissions_);
            [cmd addCompletedHandler:^(id<MTLCommandBuffer> completed) {
                @autoreleasepool {
                    try {
                        check(completed.status!=MTLCommandBufferStatusError,"Metal frame",completed.error);
                        pending->gpu_ms=1000.*(completed.GPUEndTime-completed.GPUStartTime);
                        std::lock_guard guard(lock_);
                        done_.emplace(std::move(*pending));
                    } catch(...) {
                        std::lock_guard guard(lock_);
                        error_=std::current_exception();
                    }
                    wake_();
                    dispatch_group_leave(submissions_);
                }
            }];
            [cmd commit];
            if (submitted) submitted();
            return {};
        }
        // Explicit captures must see the finished surface. Conversion is
        // confined to this renderer's worker, off the window thread.
        [cmd commit];
        if (submitted) submitted();
        [cmd waitUntilCompleted];
        check(cmd.status != MTLCommandBufferStatusError, "Metal frame", cmd.error);
        result.gpu_ms=1000.*(cmd.GPUEndTime-cmd.GPUStartTime);
        if (read) {
            auto pic = std::make_shared<Image>(w, h);
            for (unsigned y = 0; y < h; ++y) {
                auto* from = static_cast<const std::uint8_t*>(read.contents) + y * pitch;
                auto* row = pic->rgba.data() + std::size_t(y) * w * 4;
                for (unsigned x = 0; x < w; ++x) {
                    row[4 * x] = from[4 * x + 2];
                    row[4 * x + 1] = from[4 * x + 1];
                    row[4 * x + 2] = from[4 * x];
                    row[4 * x + 3] = from[4 * x + 3];
                }
            }
            result.capture = std::move(pic);
        }
        result.frame = std::move(frame);
        return result;
    }
    // nextDrawable can block for an entire refresh interval. It must not
    // occupy the thread that encodes new ink into the persistent target.
    void acquire_loop(std::stop_token stop) {
        for (;;) {
            std::unique_lock lock(lock_);
            drawable_cv_.wait(lock, [&] { return stop.stop_requested() || acquire_; });
            if (stop.stop_requested())
                return;
            lock.unlock();
            @autoreleasepool {
                const auto start = Clock::now();
                auto drawable = [layer_ nextDrawable];
                lock.lock();
                drawable_ = drawable;
                waited_ = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                acquire_ = false;
                lock.unlock();
            }
            wake_();
        }
    }
    void run(std::stop_token stop) {
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
        for (;;) {
            Job work;
            {
                std::unique_lock lock(lock_);
                cv_.wait(lock, [&] { return stop.stop_requested() || job_; });
                if (stop.stop_requested())
                    return;
                work = std::move(*job_);
                job_.reset();
            }
            @autoreleasepool {
                try {
                    auto frame = draw(std::move(work));
                    if(!frame)continue;
                    std::lock_guard lock(lock_);
                    done_.emplace(std::move(*frame));
                } catch (...) {
                    std::lock_guard lock(lock_);
                    error_ = std::current_exception();
                }
                wake_();
            }
        }
    }

public:
    Presenter(SDL_Window* win, bool hidden, std::function<void()> wake)
        : view_(win), layer_((__bridge CAMetalLayer*)SDL_Metal_GetLayer(view_.handle)),
          device_(MTLCreateSystemDefaultDevice()), wake_(std::move(wake)), hidden_(hidden) {
        check(device_ && layer_, "Initialize Metal");
        queue_ = [device_ newCommandQueue];
        check(queue_ != nil, "Create Metal queue");
        layer_.device = device_;
        // The native panel material is a sibling below the Metal view.
        // Keep the layer alpha live for that surface only.
        if (SDL_GetWindowFlags(win) & SDL_WINDOW_TRANSPARENT)
            layer_.opaque = NO;
        layer_.pixelFormat = format;
        layer_.framebufferOnly = NO;
        layer_.presentsWithTransaction = NO;
        // In a live resize AppKit may move an edge before a correctly sized
        // drawable arrives. Anchor that last frame instead of stretching it.
        layer_.contentsGravity = kCAGravityTopLeft;
        // WindowServer can keep the two most recent buffers during a
        // desktop composition. The main window may acquire the third,
        // with a single encoder mailbox and a bounded ink pipeline.
        layer_.maximumDrawableCount = (hidden || (SDL_GetWindowFlags(win)&SDL_WINDOW_UTILITY)) ? 2 : 3;
        auto vs = shader(vert_msl), fs = shader(frag_msl);
        normal_ = pipeline(vs, fs, false);
        auto simple=shader(paint_msl);
        paint_=pipeline(vs,simple,false);
        multiply_ = pipeline(vs, simple, true);
        linear_ = sampler(MTLSamplerMinMagFilterLinear);
        nearest_ = sampler(MTLSamplerMinMagFilterNearest);
        thread_ = std::jthread([this](std::stop_token stop) { run(stop); });
    }
    ~Presenter() override {
        {
            std::lock_guard lock(lock_);
            thread_.request_stop();
            acquisition_.request_stop();
        }
        cv_.notify_all();
        drawable_cv_.notify_all();
        if (acquisition_.joinable())
            acquisition_.join();
        thread_.join();
        dispatch_group_wait(submissions_,DISPATCH_TIME_FOREVER);
    }
    bool ready() const override { return available_.load() && ink_in_flight_.load() < ink_limit; }
    bool prepare_drawable(int& width,int& height) override {
        if(hidden_)return true;
        {
            std::lock_guard lock(lock_);
            if(drawable_) {
                width=int(drawable_.texture.width);
                height=int(drawable_.texture.height);
                return true;
            }
            if (acquire_)
                return false;
            if (!acquisition_.joinable())
                acquisition_ = std::jthread([this](std::stop_token stop) { acquire_loop(stop); });
            acquire_ = true;
        }
        drawable_cv_.notify_one();
        return false;
    }
    void submit(Frame frame, bool capture, bool may_stage, bool replay) override {
        {
            std::lock_guard lock(lock_);
            if (!available_)
                throw std::logic_error("An interactive frame is still being presented");
            available_ = false;
            // A drawable can arrive between prepare_drawable and submit.
            // Keep it for a fresh size check if this scene predates a resize.
            const bool take =
                drawable_ &&
                (!may_stage || (std::lround(frame.viewport.w * frame.scale) == long(drawable_.texture.width) &&
                                std::lround(frame.viewport.h * frame.scale) == long(drawable_.texture.height)));
            job_.emplace(Job{std::move(frame), capture, take ? drawable_ : nil, take ? waited_ : 0, may_stage, replay});
            if (take) {
                drawable_ = nil;
                waited_ = 0;
            }
        }
        cv_.notify_one();
    }
    std::optional<PresentedFrame> poll() override {
        std::lock_guard lock(lock_);
        if (error_)
            std::rethrow_exception(error_);
        if (!done_)
            return {};
        std::optional<PresentedFrame> result;
        result.swap(done_);
        available_ = true;
        return result;
    }
    void sync([[maybe_unused]] bool enabled) override {
#ifdef SPIDERUI_COCOA
        layer_.displaySyncEnabled = enabled;
#endif
    }
};
} // namespace
std::unique_ptr<MetalPresenter> make_presenter(SDL_Window* window, bool hidden, std::function<void()> wake) {
    return std::make_unique<Presenter>(window, hidden, std::move(wake));
}
} // namespace spiderui::detail

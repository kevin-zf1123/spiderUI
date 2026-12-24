#include "internal.hpp"
#include "draw_common.hpp"
#include "backdrop.hpp"
#include "ui_vert.hpp"
#include "ui_frag.hpp"
#include "ui_paint.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

namespace spiderui::detail {
[[noreturn]] void fail(std::string_view op) {
    throw std::runtime_error(std::string(op) + ": " + SDL_GetError());
}
namespace {
template <class T, auto Release> struct Deleter {
    SDL_GPUDevice* device{};
    void operator()(T* p) const { Release(device, p); }
};
template <class T, auto Release> using Handle = std::unique_ptr<T, Deleter<T, Release>>;
using Texture = Handle<SDL_GPUTexture, SDL_ReleaseGPUTexture>;
using Shader = Handle<SDL_GPUShader, SDL_ReleaseGPUShader>;
using Sampler = Handle<SDL_GPUSampler, SDL_ReleaseGPUSampler>;
using Pipeline = Handle<SDL_GPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline>;
using Kernel = Handle<SDL_GPUComputePipeline, SDL_ReleaseGPUComputePipeline>;
using Transfer = Handle<SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;
using Fence = Handle<SDL_GPUFence, SDL_ReleaseGPUFence>;
using DevicePtr = std::unique_ptr<SDL_GPUDevice, decltype(&SDL_DestroyGPUDevice)>;
struct Command {
    SDL_GPUCommandBuffer* cmd;
    explicit Command(SDL_GPUDevice* d) : cmd(SDL_AcquireGPUCommandBuffer(d)) {
        if (!cmd)
            fail("Acquire GPU commands");
    }
    ~Command() {
        if (cmd)
            SDL_CancelGPUCommandBuffer(cmd);
    }
    SDL_GPUCommandBuffer* take() { return std::exchange(cmd, nullptr); }
};
struct Pass {
    SDL_GPURenderPass* pass{};
    SDL_GPUGraphicsPipeline* current{};
    void bind(SDL_GPUGraphicsPipeline* pipeline) {
        // Rebinding the same Vulkan pipeline also invalidates its resource
        // and uniform descriptor sets in SDL. Keep consecutive draws on it.
        if (current != pipeline) {
            SDL_BindGPUGraphicsPipeline(pass, pipeline);
            current = pipeline;
        }
    }
    void end() {
        if (pass)
            SDL_EndGPURenderPass(std::exchange(pass, nullptr));
        current = nullptr;
    }
    ~Pass() { end(); }
};
struct TextureData {
    Texture texture;
    Uint32 width{}, height{};
    bool used{}, retained{};
    std::uint64_t cost() const { return std::uint64_t(width) * height * 4; }
};
constexpr auto format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
const char* driver_name(Backend b) {
    if (b == Backend::Metal)
        return "metal";
    if (b == Backend::Vulkan)
        return "vulkan";
#ifdef __APPLE__
    return "metal";
#else
    return "vulkan";
#endif
}
SDL_GPUDevice* create_device(Backend backend,bool low_power) {
    struct Properties {
        SDL_PropertiesID id = SDL_CreateProperties();
        ~Properties() {
            if (id)
                SDL_DestroyProperties(id);
        }
    } p;
    if (!p.id || !SDL_SetBooleanProperty(p.id, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false) ||
        !SDL_SetBooleanProperty(p.id,SDL_PROP_GPU_DEVICE_CREATE_PREFERLOWPOWER_BOOLEAN,low_power) ||
        !SDL_SetStringProperty(p.id, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, driver_name(backend)) ||
        !SDL_SetBooleanProperty(p.id, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true) ||
        !SDL_SetBooleanProperty(p.id, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, true))
        fail("Configure GPU backend");
    // The compositor draws direct 2D triangles with a scissor, without
    // depth or anisotropic sampling. Do not request unused device features.
    for (auto key : {SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN,
                     SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN,
                     SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN,
                     SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN})
        if (!SDL_SetBooleanProperty(p.id, key, false))
            fail("Configure GPU features");
    return SDL_CreateGPUDeviceWithProperties(p.id);
}
Uint32 dimension(double d) {
    double value = std::round(d);
    if (!(value >= 1 && value <= INT32_MAX))
        throw std::length_error("Invalid GPU dimension");
    return Uint32(value);
}
struct Layout {
    Uint32 pitch, size;
    Layout(Uint32 w, Uint32 h, Uint32 pixel) {
        // Use tightly packed uploads. SDL Metal derives its stride from the region width.
        const auto row = std::uint64_t(w) * pixel;
        if (!h || !w || row > UINT32_MAX / h)
            throw std::length_error("SDL GPU transfer exceeds Uint32");
        pitch = Uint32(row);
        size = pitch * h;
    }
};
} // namespace

struct Renderer::State {
    DevicePtr owner;
    SDL_GPUDevice* device;
    bool metal;
    bool paced{};
    bool pending_display{};
    Fence submitted;
    Sampler linear, nearest;
    Pipeline pipeline, paint, multiply;
    TextureData target, backdrop, filtered, white, composition;
    Transfer staging;
    static constexpr Uint32 chunk_size = 64 * 1024;
    ImageBlurCache<TextureData> image_cache;
    Backdrops backdrops;
    DisplayList display_list;
    LabelCache<TextureData> labels;
    std::map<Picture, TextureData> images;
    std::map<const ImageKernel*, Kernel> kernels;
    std::array<TextureData, ImagePlan::max_slots> scratch;
    bool computing{};
    struct Lens {
        Glass g;
        float scale;
        float reach;
        TextureData texture;
    };
    std::vector<Lens> profiles;
    explicit State(Backend b,bool low_power)
        : owner(create_device(b,low_power), SDL_DestroyGPUDevice), device(owner.get()),
          metal(std::string_view(driver_name(b)) == "metal") {
        if (!device)
            fail("Create GPU device");
        linear = sampler(SDL_GPU_FILTER_LINEAR);
        nearest = sampler(SDL_GPU_FILTER_NEAREST);
        auto vs = shader(true), fs = shader(false);
        SDL_GPUColorTargetDescription color{};
        color.format = format;
        auto& blend = color.blend_state;
        blend.enable_blend = true;
        blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
        blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = vs.get();
        info.fragment_shader = fs.get();
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        info.rasterizer_state.enable_depth_clip = true;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        pipeline = Pipeline(SDL_CreateGPUGraphicsPipeline(device, &info), {device});
        if (!pipeline)
            fail("Create UI pipeline");
        auto ordinary=shader(false,true);
        info.fragment_shader=ordinary.get();
        paint=Pipeline(SDL_CreateGPUGraphicsPipeline(device,&info),{device});
        if(!paint)fail("Create paint pipeline");
        blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_DST_COLOR;
        blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        multiply = Pipeline(SDL_CreateGPUGraphicsPipeline(device, &info), {device});
        if (!multiply)
            fail("Create multiply pipeline");
    }
    ~State() { SDL_WaitForGPUIdle(device); }
    Sampler sampler(SDL_GPUFilter filter) {
        SDL_GPUSamplerCreateInfo s{};
        s.min_filter = s.mag_filter = filter;
        s.address_mode_u = s.address_mode_v = s.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        Sampler out(SDL_CreateGPUSampler(device, &s), {device});
        if (!out)
            fail("Create sampler");
        return out;
    }
    Shader shader(bool vertex,bool simple=false) {
        SDL_GPUShaderCreateInfo s{};
        if (metal) {
            s.code = reinterpret_cast<const Uint8*>(vertex ? vert_msl : simple ? paint_msl : frag_msl);
            s.code_size = vertex ? sizeof(vert_msl) : simple ? sizeof(paint_msl) : sizeof(frag_msl);
            s.entrypoint = "main0";
            s.format = SDL_GPU_SHADERFORMAT_MSL;
        } else {
            s.code = vertex ? vert_spv : simple ? paint_spv : frag_spv;
            s.code_size = vertex ? sizeof(vert_spv) : simple ? sizeof(paint_spv) : sizeof(frag_spv);
            s.entrypoint = "main";
            s.format = SDL_GPU_SHADERFORMAT_SPIRV;
        }
        s.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
        s.num_samplers = vertex ? 0 : 2;
        s.num_uniform_buffers = 1;
        Shader out(SDL_CreateGPUShader(device, &s), {device});
        if (!out)
            fail("Compile UI shader");
        return out;
    }
    TextureData texture(Uint32 w, Uint32 h, bool render = false, SDL_GPUTextureFormat fmt = format,
                        bool writable = false) {
        SDL_GPUTextureCreateInfo t{};
        t.type = SDL_GPU_TEXTURETYPE_2D;
        t.format = fmt;
        t.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        if (render)
            t.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        if (writable)
            t.usage |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
        t.width = w;
        t.height = h;
        t.layer_count_or_depth = 1;
        t.num_levels = 1;
        Texture out(SDL_CreateGPUTexture(device, &t), {device});
        if (!out) {
            const std::string status=SDL_GetError();
            throw std::runtime_error("Create GPU texture " + std::to_string(w) + "x" + std::to_string(h) +
                                     (render ? " target: " : " sampler: ") + status);
        }
        return {std::move(out), w, h, true};
    }
    Transfer buffer(SDL_GPUTransferBufferUsage usage, Uint32 size) {
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = usage;
        info.size = size;
        Transfer t(SDL_CreateGPUTransferBuffer(device, &info), {device});
        if (!t)
            fail("Allocate staging buffer");
        return t;
    }
    TextureData upload(SDL_GPUCommandBuffer* cmd, Uint32 w, Uint32 h, const void* data, bool optical = false) {
        const Uint32 pixel = optical ? 16 : 4;
        const Layout layout(w, h, pixel);
        auto result = texture(w, h, false, optical ? SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT : format);
        // A paced window has one submission in flight. Reuse small upload
        // buffers across ticks. Cycling on map also separates several ink
        // tiles uploaded by the same command buffer.
        const bool small = paced && !metal && layout.size <= chunk_size;
        Transfer large;
        auto& transfer = small ? staging : large;
        if (!transfer)
            transfer = buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, small ? chunk_size : layout.size);
        auto* ptr = static_cast<Uint8*>(SDL_MapGPUTransferBuffer(device, transfer.get(), small));
        if (!ptr)
            fail("Map upload buffer");
        for (Uint32 y = 0; y < h; ++y)
            std::memcpy(ptr + std::size_t(y) * layout.pitch,
                        static_cast<const Uint8*>(data) + std::size_t(y) * w * pixel,
                        w * pixel);
        SDL_UnmapGPUTransferBuffer(device, transfer.get());
        const SDL_GPUTextureTransferInfo from{transfer.get(), 0, layout.pitch / pixel, h};
        const SDL_GPUTextureRegion to{result.texture.get(), 0, 0, 0, 0, 0, w, h, 1};
        auto* copy = SDL_BeginGPUCopyPass(cmd);
        if (!copy)
            fail("Begin texture upload");
        SDL_UploadToGPUTexture(copy, &from, &to, false);
        SDL_EndGPUCopyPass(copy);
        return result;
    }
    SDL_GPUComputePipeline* kernel(const ImageKernel* k) {
        if (auto at = kernels.find(k); at != kernels.end())
            return at->second.get();
        SDL_GPUComputePipelineCreateInfo spec{};
        spec.code = static_cast<const Uint8*>(k->code);
        spec.code_size = k->bytes;
        spec.format = metal ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_SPIRV;
        spec.entrypoint = metal ? "main0" : "main";
        spec.num_samplers = 3;
        spec.num_readwrite_storage_textures = 1;
        spec.num_uniform_buffers = 1;
        spec.threadcount_x = k->group_x;
        spec.threadcount_y = k->group_y;
        spec.threadcount_z = 1;
        auto p = Kernel(SDL_CreateGPUComputePipeline(device, &spec), {device});
        return kernels.emplace(k, std::move(p)).first->second.get();
    }
    void execute(SDL_GPUCommandBuffer* cmd, const Picture& pic, TextureData& t) {
        const auto& plan = *pic->compute;
        const auto w = pic->width, h = pic->height;
        std::array<SDL_GPUTexture*, ImagePlan::max_slots> slots{};
        for (std::size_t i = 0; i < plan.inputs.size(); ++i) {
            const auto& input = plan.inputs[i];
            slots[i] = picture(cmd, input, images[input]).texture.get();
        }
        for (const auto& step : plan.steps)
            if (!kernel(step.kernel)) {
                if (!plan.fallback)
                    fail("Compile image kernel");
                std::vector<std::uint8_t> bytes(std::size_t(w) * h * 4);
                plan.fallback(bytes);
                t = upload(cmd, w, h, bytes.data());
                return;
            }
        for (const auto& step : plan.steps) {
            const auto* k = step.kernel;
            auto& dest = &step == &plan.steps.back() ? t : scratch[step.output];
            if (dest.width != w || dest.height != h || !dest.texture)
                dest = texture(w, h, false, format, true);
            SDL_GPUStorageTextureReadWriteBinding write{};
            write.texture = dest.texture.get();
            SDL_GPUTextureSamplerBinding read[] = {{slots[step.source], nearest.get()},
                                                   {slots[step.base], nearest.get()},
                                                   {slots[step.mask], nearest.get()}};
            SDL_PushGPUComputeUniformData(cmd, 0, step.uniforms.data(), Uint32(step.uniforms.size() * 4));
            auto* pass = SDL_BeginGPUComputePass(cmd, &write, 1, nullptr, 0);
            if (!pass)
                fail("Begin image kernel");
            SDL_BindGPUComputePipeline(pass, kernel(k));
            SDL_BindGPUComputeSamplers(pass, 0, read, 3);
            const auto sx = k->group_x * step.span_x, sy = k->group_y * step.span_y;
            SDL_DispatchGPUCompute(pass, 1 + (w - 1) / sx, 1 + (h - 1) / sy, 1);
            SDL_EndGPUComputePass(pass);
            slots[step.output] = dest.texture.get();
        }
    }
    TextureData& picture(SDL_GPUCommandBuffer* cmd, const Picture& pic, TextureData& t) {
        if (pic && pic->compute) {
            computing = true;
            if (!t.texture)
                execute(cmd, pic, t);
            else
                for (const auto& source : pic->compute->inputs)
                    if (auto at = images.find(source); at != images.end())
                        at->second.used = true;
            t.used = true;
            return t;
        }
        if (!pic || !pic->width || !pic->height || std::uint64_t(pic->width) * pic->height > pic->rgba.size() / 4)
            throw std::invalid_argument("Invalid UI image");
        if (!t.texture)
            t = upload(cmd, pic->width, pic->height, pic->rgba.data());
        t.used = true;
        return t;
    }
    const Lens& lens(SDL_GPUCommandBuffer* cmd, const Glass& g, float scale) {
        for (auto& p : profiles)
            if (p.g == g && p.scale == scale) {
                p.texture.used = true;
                return p;
            }
        const auto profile = bake(g, scale);
        auto t = upload(cmd, dimension(double(profile.columns())), profile.rows, profile.samples.data(), true);
        profiles.push_back({g, scale, profile.reach, std::move(t)});
        return profiles.back();
    }
    void filter(SDL_GPUCommandBuffer* cmd,SDL_GPUTexture* src,SDL_GPUTexture* dst,
                const ShaderArguments& args,std::span<const BackdropArea> areas,bool vertical) {
        SDL_GPUColorTargetInfo attachment{};
        attachment.texture=dst;
        attachment.load_op=SDL_GPU_LOADOP_DONT_CARE;
        attachment.store_op=SDL_GPU_STOREOP_STORE;
        Pass screen;
        screen.pass=SDL_BeginGPURenderPass(cmd,&attachment,1,nullptr);
        if(!screen.pass)fail("Begin frosted backdrop");
        screen.bind(paint.get());
        const SDL_GPUTextureSamplerBinding source[] = {{src, linear.get()}, {white.texture.get(), linear.get()}};
        SDL_BindGPUFragmentSamplers(screen.pass, 0, source, 2);
        SDL_PushGPUVertexUniformData(cmd,0,args.geometry.data(),sizeof(args.geometry));
        SDL_PushGPUFragmentUniformData(cmd,0,&args.fragment,sizeof(args.fragment));
        if(areas.empty())SDL_DrawGPUPrimitives(screen.pass,4,1,0,0);
        for(const auto& part:areas) {
            const auto first=vertical?part.y:part.first_row;
            const auto last=vertical?part.bottom:part.last_row;
            const SDL_Rect region{int(part.x),int(first),int(part.right-part.x),int(last-first)};
            SDL_SetGPUScissor(screen.pass,&region);
            SDL_DrawGPUPrimitives(screen.pass,4,1,0,0);
        }
    }
    // The last finished scene lives in target. If the compositor is late,
    // replay only the final blit after its fence, never the entire UI pass.
    bool present(SDL_GPUCommandBuffer* cmd,SDL_Window* window,bool nonblocking) {
        SDL_GPUTexture* surface{};
        Uint32 sw{},sh{};
        auto acquire=nonblocking?SDL_AcquireGPUSwapchainTexture:SDL_WaitAndAcquireGPUSwapchainTexture;
        if(!acquire(cmd,window,&surface,&sw,&sh))fail("Acquire display");
        if(!surface)return false;
        SDL_GPUBlitInfo b{};
        b.source={target.texture.get(),0,0,0,0,target.width,target.height};
        b.destination={surface,0,0,0,0,sw,sh};
        b.load_op=SDL_GPU_LOADOP_DONT_CARE;
        b.filter=SDL_GPU_FILTER_NEAREST;
        if (sw != target.width || sh != target.height) {
            // On a surface resize the compositor can return a new extent
            // before the matching layout event. Never stretch the old page.
            const double size = std::min(double(sw) / target.width, double(sh) / target.height);
            const auto w = std::clamp(Uint32(std::lround(size * target.width)), 1u, sw);
            const auto h = std::clamp(Uint32(std::lround(size * target.height)), 1u, sh);
            b.destination = {surface, 0, 0, (sw - w) / 2, (sh - h) / 2, w, h};
            b.load_op = SDL_GPU_LOADOP_CLEAR;
            b.clear_color = {0, 0, 0, 1};
            b.filter = SDL_GPU_FILTER_LINEAR;
        }
        SDL_BlitGPUTexture(cmd,&b);
        return true;
    }
    void submit(Command& command) {
        submitted=Fence(SDL_SubmitGPUCommandBufferAndAcquireFence(command.take()),{device});
        if(!submitted)fail("Submit interactive frame");
    }
    std::shared_ptr<Image> draw(const Frame& frame, float scale, SDL_Window* window, bool readback) {
        if (frame.scale != scale)
            throw std::invalid_argument("Frame and GPU scale must match");
        const auto w = dimension(frame.viewport.w * scale), h = dimension(frame.viewport.h * scale);
        Command command(device);
        auto* cmd = command.cmd;
        const bool resized = w != target.width || h != target.height;
        if (resized && (frame.damage.size() != 1 || frame.damage.front() != frame.viewport))
            throw std::logic_error("A new GPU target requires a complete frame");
        if (resized) {
            labels.clear();
            target = texture(w, h, true);
            backdrops.reset();
            backdrop = {};
            filtered = {};
        }
        auto& output = display_list.output();
        if (!output.empty() && (!composition.texture || composition.width != w || composition.height != h))
            composition = texture(w, h, true);
        if (resized)
            composition = {};
        auto& surface = output.empty() ? target : composition;
        if (!white.texture) {
            const Uint32 white_pixel = UINT32_MAX;
            white = upload(cmd, 1, 1, &white_pixel);
        }
#ifdef __APPLE__
        labels.prepare(frame,[&](TextureData& target,const Picture& pixels){picture(cmd,pixels,target);});
#endif
        struct Prepared {
            Rect bounds;
            SDL_GPUTexture* source;
            SDL_GPUTexture* optical;
            float reach{};
        };
        std::vector<Prepared> bindings;
        bindings.reserve(frame.draws.size());
        for (auto& d : frame.draws) {
            Prepared item{d.rect, white.texture.get(), white.texture.get()};
            if (d.kind == Primitive::Image || d.kind == Primitive::Multiply || d.kind == Primitive::MaskOutline)
                item.source = picture(cmd, d.image, images[d.image]).texture.get();
            if (d.color_cube)
                item.optical = picture(cmd, d.color_cube, images[d.color_cube]).texture.get();
            if (d.kind == Primitive::Text) {
                auto& t = labels[{d.text, d.font_size * scale}];
                if (!t.texture)
                    picture(cmd, raster_text(d.text, d.font_size * scale), t);
                t.used = true;
                item.source = t.texture.get();
                auto& b = item.bounds;
                position_label(d, b, float(t.width), float(t.height), scale);
            }
            if (d.kind == Primitive::Glass) {
                const auto& profile = lens(cmd, d.glass, scale);
                item.optical = profile.texture.texture.get();
                item.reach = profile.reach;
            }
            bindings.push_back(item);
        }
        backdrops.prepare(frame,w,h,[&](std::size_t index,const Draw&){return bindings[index].reach;});
        if(backdrops.needs_capture() && !backdrop.texture)backdrop=texture(w,h,true);
        auto blur_source=[&](const ImageBlur& blur,const Picture&) {
            auto scratch=texture(blur.width,blur.height,true);
            auto result=texture(blur.width,blur.height,true);
            filter(cmd,bindings[blur.image].source,scratch.texture.get(),image_blur_arguments(blur,false),{},false);
            filter(cmd,scratch.texture.get(),result.texture.get(),image_blur_arguments(blur,true),{},true);
            return result;
        };
        image_cache.prepare(frame,backdrops.image_blurs(),blur_source);
        Pass pass;
        const bool background=clear_background(frame);
        bool clear = background || resized || frame.transparent || !output.empty();
        auto begin = [&] {
            if (pass.pass)
                return;
            SDL_GPUColorTargetInfo t{};
            t.texture = surface.texture.get();
            if(clear && background) {
                const auto c=frame.draws.front().fill;
                t.clear_color={c.r,c.g,c.b,1};
            }
            t.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            t.store_op = SDL_GPU_STOREOP_STORE;
            pass.pass = SDL_BeginGPURenderPass(cmd, &t, 1, nullptr);
            if (!pass.pass)
                fail("Begin UI pass");
            clear = false;
        };
        if (clear)
            begin();
        for (std::size_t i = background?1:0; i < frame.draws.size(); ++i) {
            const auto& d = frame.draws[i];
            const auto& item = bindings[i];
            const auto r = item.bounds;
            auto clip = d.clip.clipped(frame.viewport);
            if (clip.empty() || r.empty())
                continue;
            const int l = int(std::floor(clip.x * scale)), t = int(std::floor(clip.y * scale));
            const int right = std::min<int>(w, int(std::ceil((clip.x + clip.w) * scale)));
            const int bottom = std::min<int>(h, int(std::ceil((clip.y + clip.h) * scale)));
            if (l >= right || t >= bottom)
                continue;
            if (const auto* batch=backdrops.next(i)) {
                pass.end();
                if (d.glass.frost>0) {
                    if(!filtered.texture)filtered=texture(w,h,true);
                    filter(cmd, surface.texture.get(), filtered.texture.get(), frost_arguments(d, frame, false),
                           batch->areas, false);
                    filter(cmd,filtered.texture.get(),backdrop.texture.get(),frost_arguments(d,frame,true),batch->areas,true);
                } else {
                    SDL_GPUTextureLocation from{},to{};
                    from.texture = surface.texture.get();
                    to.texture = backdrop.texture.get();
                    auto* copy=SDL_BeginGPUCopyPass(cmd);
                    if (!copy)fail("Capture glass backdrop");
                    for(const auto& part:batch->areas) {
                        from.x=to.x=part.x;from.y=to.y=part.y;
                        SDL_CopyGPUTextureToTexture(copy,&from,&to,part.right-part.x,part.bottom-part.y,1,false);
                    }
                    SDL_EndGPUCopyPass(copy);
                }
            }
            auto map=backdrops.underlay(i);
            TextureData temporary;
            if(map.deferred) {
                pass.end();
                temporary=blur_source(backdrops.deferred(map.deferred),frame.draws[map.image].image);
            }
            begin();
            const bool optical=optical_pipeline(d);
            pass.bind(d.kind==Primitive::Multiply?multiply.get():optical?pipeline.get():paint.get());
            SDL_Rect scissor{l, t, right - l, bottom - t};
            SDL_SetGPUScissor(pass.pass, &scissor);
            auto* source=item.source;
            if(map.deferred)source=temporary.texture.get();
            else if(map)source=map.filtered?image_cache[map.filtered].texture.get():bindings[map.image].source;
            else if(d.kind==Primitive::Glass && d.glass_base.a!=1)source=backdrop.texture.get();
            const SDL_GPUTextureSamplerBinding samplers[] = {
                {source, d.sampling == Sampling::Nearest ? nearest.get() : linear.get()},
                {item.optical, optical ? nearest.get() : linear.get()}};
            SDL_BindGPUFragmentSamplers(pass.pass, 0, samplers, 2);
            auto [params, vertex] = shader_arguments(d, r, frame);
            if(map)sample_original(params,map);
            SDL_PushGPUVertexUniformData(cmd, 0, vertex.data(), sizeof(vertex));
            SDL_PushGPUFragmentUniformData(cmd, 0, &params, sizeof(params));
            SDL_DrawGPUPrimitives(pass.pass, d.vertices(), 1, 0, 0);
        }
        pass.end();
        if (!output.empty()) {
            auto* copy = SDL_BeginGPUCopyPass(cmd);
            if (!copy)
                fail("Publish optical damage");
            for (auto r : output) {
                SDL_GPUTextureLocation from{}, to{};
                from.texture = surface.texture.get();
                to.texture = target.texture.get();
                from.x = to.x = std::min(w, Uint32(std::round(r.x * scale)));
                from.y = to.y = std::min(h, Uint32(std::round(r.y * scale)));
                const auto right = std::min(w, Uint32(std::round((r.x + r.w) * scale)));
                const auto bottom = std::min(h, Uint32(std::round((r.y + r.h) * scale)));
                if (from.x < right && from.y < bottom)
                    SDL_CopyGPUTextureToTexture(copy, &from, &to, right - from.x, bottom - from.y, 1, false);
            }
            SDL_EndGPUCopyPass(copy);
        }
        Transfer download;
        Uint32 stride = 0;
        if (readback) {
            const Layout layout(w, h, 4);
            stride = layout.pitch;
            download = buffer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, layout.size);
            SDL_GPUTextureRegion src{target.texture.get(), 0, 0, 0, 0, 0, w, h, 1};
            SDL_GPUTextureTransferInfo dst{download.get(), 0, stride / 4, h};
            auto* copy = SDL_BeginGPUCopyPass(cmd);
            if (!copy)
                fail("Begin readback");
            SDL_DownloadFromGPUTexture(copy, &src, &dst);
            SDL_EndGPUCopyPass(copy);
        }
        if(window) {
            bool interactive=paced && !readback && !(SDL_GetWindowFlags(window)&SDL_WINDOW_HIDDEN);
            pending_display=!present(cmd,window,interactive) && interactive;
        }
        std::shared_ptr<Image> result;
        if (readback) {
            Fence fence(SDL_SubmitGPUCommandBufferAndAcquireFence(command.take()), {device});
            auto* f = fence.get();
            if (!f || !SDL_WaitForGPUFences(device, true, &f, 1))
                fail("Wait for UI readback");
            auto image = std::make_shared<Image>(w, h);
            auto* data = static_cast<const Uint8*>(SDL_MapGPUTransferBuffer(device, download.get(), false));
            if (!data)
                fail("Map readback");
            for (Uint32 y = 0; y < h; ++y)
                std::memcpy(image->rgba.data() + std::size_t(y) * w * 4, data + std::size_t(y) * stride, w * 4);
            SDL_UnmapGPUTransferBuffer(device, download.get());
            result = std::move(image);
        } else if (paced && window) {
            submit(command);
        } else if (!SDL_SubmitGPUCommandBuffer(command.take()))
            fail("Submit UI frame");
        if (!computing)
            scratch = {};
        computing = false;
        retire_textures(frame, images, labels, profiles, [](auto& profile) -> auto& { return profile.texture; });
        return result;
    }
};
Renderer::Renderer(Backend b,bool low_power) : state_(std::make_unique<State>(b,low_power)) {
}
Renderer::~Renderer() = default;
SDL_GPUDevice* Renderer::device() const {
    return state_->device;
}
std::string_view Renderer::driver() const {
    return SDL_GetGPUDeviceDriver(device());
}
void Renderer::pace_frames() {
    state_->paced = true;
}
bool Renderer::ready() const {
    return !state_->submitted || SDL_QueryGPUFence(state_->device, state_->submitted.get());
}
bool Renderer::pending_display() const {return state_->pending_display;}
bool Renderer::retry_display(SDL_Window* window) {
    if(!pending_display() || !ready() || (SDL_GetWindowFlags(window)&(SDL_WINDOW_HIDDEN|SDL_WINDOW_MINIMIZED)))
        return false;
    Command cmd(device());
    if(!state_->present(cmd.cmd,window,true))return false;
    state_->submit(cmd);
    state_->pending_display=false;
    return true;
}
std::shared_ptr<Image> Renderer::draw(const Frame& f, float s, SDL_Window* w, bool readback) {
    try {
        return state_->draw(state_->display_list.refine(f, true), s, w, readback);
    } catch (...) {
        // A cancelled upload invalidates both new textures and the
        // composited target. Resume only from a complete scene repaint.
        state_->labels.clear();
        state_->images.clear();
        state_->scratch = {};
        state_->profiles.clear();
        state_->white = {};
        state_->target = {};
        state_->backdrop = {};
        state_->backdrops.reset();
        state_->display_list.reset();
        state_->pending_display=false;
        state_->filtered = {};
        state_->image_cache.clear();
        throw;
    }
}
} // namespace spiderui::detail
namespace spiderui {
struct Offscreen::Impl {
    detail::Video video;
    detail::Renderer renderer;
    explicit Impl(Backend b) : renderer(b) {}
};
Offscreen::Offscreen(Backend b) : p_(std::make_unique<Impl>(b)) {
}
Offscreen::~Offscreen() = default;
Picture Offscreen::render(const Frame& f, float s) {
    return p_->renderer.draw(f, s, nullptr, true);
}
void Offscreen::submit(const Frame& f, float scale) {
    p_->renderer.draw(f, scale, nullptr, false);
}
void Offscreen::wait_idle() {
    if (!SDL_WaitForGPUIdle(p_->renderer.device()))
        detail::fail("Wait for offscreen images");
}
std::string_view Offscreen::driver() const {
    return p_->renderer.driver();
}
} // namespace spiderui

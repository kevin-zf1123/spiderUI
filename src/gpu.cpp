#include "internal.hpp"
#include "draw_common.hpp"
#include "ui_vert.hpp"
#include "ui_frag.hpp"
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
    void end() {
        if (pass)
            SDL_EndGPURenderPass(std::exchange(pass, nullptr));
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
SDL_GPUDevice* create_device(Backend backend) {
    struct Properties {
        SDL_PropertiesID id = SDL_CreateProperties();
        ~Properties() {
            if (id)
                SDL_DestroyProperties(id);
        }
    } p;
    if (!p.id || !SDL_SetBooleanProperty(p.id, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false) ||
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
    Fence submitted;
    Sampler linear, nearest;
    Pipeline pipeline, multiply;
    TextureData target, backdrop, filtered, white;
    LabelCache<TextureData> labels;
    std::map<Picture, TextureData> images;
    struct Lens {
        Glass g;
        float scale;
        float reach;
        TextureData texture;
    };
    std::vector<Lens> profiles;
    explicit State(Backend b)
        : owner(create_device(b), SDL_DestroyGPUDevice), device(owner.get()),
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
    Shader shader(bool vertex) {
        SDL_GPUShaderCreateInfo s{};
        if (metal) {
            s.code = reinterpret_cast<const Uint8*>(vertex ? vert_msl : frag_msl);
            s.code_size = vertex ? sizeof(vert_msl) : sizeof(frag_msl);
            s.entrypoint = "main0";
            s.format = SDL_GPU_SHADERFORMAT_MSL;
        } else {
            s.code = vertex ? vert_spv : frag_spv;
            s.code_size = vertex ? sizeof(vert_spv) : sizeof(frag_spv);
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
    TextureData texture(Uint32 w, Uint32 h, bool render = false, SDL_GPUTextureFormat fmt = format) {
        SDL_GPUTextureCreateInfo t{};
        t.type = SDL_GPU_TEXTURETYPE_2D;
        t.format = fmt;
        t.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        if (render)
            t.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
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
        auto transfer = buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, layout.size);
        auto* ptr = static_cast<Uint8*>(SDL_MapGPUTransferBuffer(device, transfer.get(), false));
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
    TextureData& picture(SDL_GPUCommandBuffer* cmd, const Picture& pic, TextureData& t) {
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
        auto t = upload(cmd, dimension(double(profile.samples.size())), 1, profile.samples.data(), true);
        profiles.push_back({g, scale, profile.reach, std::move(t)});
        return profiles.back();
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
            backdrop = {};
            filtered = {};
        }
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
                if (d.glass_base.a != 1) {
                    if (!backdrop.texture)
                        backdrop = texture(w,h,true);
                    if (d.glass.frost>0 && !filtered.texture)
                        filtered=texture(w,h,true);
                    item.source = backdrop.texture.get();
                }
                const auto& profile = lens(cmd, d.glass, scale);
                item.optical = profile.texture.texture.get();
                item.reach = profile.reach;
            }
            bindings.push_back(item);
        }
        Pass pass;
        bool clear = resized || frame.transparent;
        auto begin = [&] {
            if (pass.pass)
                return;
            SDL_GPUColorTargetInfo t{};
            t.texture = target.texture.get();
            t.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            t.store_op = SDL_GPU_STOREOP_STORE;
            pass.pass = SDL_BeginGPURenderPass(cmd, &t, 1, nullptr);
            if (!pass.pass)
                fail("Begin UI pass");
            clear = false;
        };
        if (clear)
            begin();
        for (std::size_t i = 0; i < frame.draws.size(); ++i) {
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
            if (d.kind == Primitive::Glass && d.glass_base.a != 1) {
                pass.end();
                const auto margin = std::ceil(double(item.reach)*scale)+2;
                const auto x=Uint32(std::max(0.,l-margin)), y=Uint32(std::max(0.,t-margin));
                const auto cx=Uint32(std::min(double(w),right+margin)), cy=Uint32(std::min(double(h),bottom+margin));
                if (d.glass.frost>0) {
                    const auto radius=std::ceil(3.*d.glass.frost*scale/std::sqrt(2.))+1;
                    auto filter=[&](SDL_GPUTexture* src,SDL_GPUTexture* dst,bool vertical) {
                        const int first=vertical ? y : int(std::max(0.,y-radius));
                        const int last=vertical ? cy : int(std::min(double(h),cy+radius));
                        SDL_GPUColorTargetInfo attachment{};
                        attachment.texture=dst;
                        attachment.load_op=SDL_GPU_LOADOP_DONT_CARE;
                        attachment.store_op=SDL_GPU_STOREOP_STORE;
                        Pass screen;
                        screen.pass=SDL_BeginGPURenderPass(cmd,&attachment,1,nullptr);
                        if (!screen.pass)fail("Begin frosted backdrop");
                        SDL_Rect clip{int(x),first,int(cx-x),last-first};
                        SDL_SetGPUScissor(screen.pass,&clip);
                        SDL_BindGPUGraphicsPipeline(screen.pass,pipeline.get());
                        const SDL_GPUTextureSamplerBinding sources[]={{src,linear.get()},{white.texture.get(),nearest.get()}};
                        SDL_BindGPUFragmentSamplers(screen.pass,0,sources,2);
                        const auto args=frost_arguments(d,frame,vertical);
                        SDL_PushGPUVertexUniformData(cmd,0,args.geometry.data(),sizeof(args.geometry));
                        SDL_PushGPUFragmentUniformData(cmd,0,&args.fragment,sizeof(args.fragment));
                        SDL_DrawGPUPrimitives(screen.pass,4,1,0,0);
                        screen.end();
                    };
                    filter(target.texture.get(),filtered.texture.get(),false);
                    filter(filtered.texture.get(),backdrop.texture.get(),true);
                } else {
                    SDL_GPUTextureLocation from{},to{};
                    from.texture=target.texture.get();to.texture=backdrop.texture.get();
                    from.x=to.x=x;from.y=to.y=y;
                    auto* copy=SDL_BeginGPUCopyPass(cmd);
                    if (!copy)fail("Capture glass backdrop");
                    SDL_CopyGPUTextureToTexture(copy,&from,&to,cx-x,cy-y,1,false);
                    SDL_EndGPUCopyPass(copy);
                }
            }
            begin();
            SDL_BindGPUGraphicsPipeline(pass.pass, d.kind == Primitive::Multiply ? multiply.get() : pipeline.get());
            SDL_Rect scissor{l, t, right - l, bottom - t};
            SDL_SetGPUScissor(pass.pass, &scissor);
            const SDL_GPUTextureSamplerBinding samplers[] = {
                {item.source, d.sampling == Sampling::Nearest ? nearest.get() : linear.get()},
                {item.optical, nearest.get()}};
            SDL_BindGPUFragmentSamplers(pass.pass, 0, samplers, 2);
            auto [params, vertex] = shader_arguments(d, r, frame);
            SDL_PushGPUVertexUniformData(cmd, 0, vertex.data(), sizeof(vertex));
            SDL_PushGPUFragmentUniformData(cmd, 0, &params, sizeof(params));
            SDL_DrawGPUPrimitives(pass.pass, 4, 1, 0, 0);
        }
        pass.end();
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
        if (window) {
            SDL_GPUTexture* surface{};
            Uint32 sw{}, sh{};
            if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &surface, &sw, &sh))
                fail("Acquire display");
            if (surface) {
                SDL_GPUBlitInfo b{};
                b.source = {target.texture.get(), 0, 0, 0, 0, w, h};
                b.destination = {surface, 0, 0, 0, 0, sw, sh};
                b.load_op = SDL_GPU_LOADOP_DONT_CARE;
                b.filter = SDL_GPU_FILTER_NEAREST;
                SDL_BlitGPUTexture(cmd, &b);
            }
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
            submitted = Fence(SDL_SubmitGPUCommandBufferAndAcquireFence(command.take()), {device});
            if (!submitted)
                fail("Submit interactive frame");
        } else if (!SDL_SubmitGPUCommandBuffer(command.take()))
            fail("Submit UI frame");
        retire_textures(frame, images, labels, profiles, [](auto& profile) -> auto& { return profile.texture; });
        return result;
    }
};
Renderer::Renderer(Backend b) : state_(std::make_unique<State>(b)) {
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
std::shared_ptr<Image> Renderer::draw(const Frame& f, float s, SDL_Window* w, bool readback) {
    try {
        return state_->draw(f, s, w, readback);
    } catch (...) {
        // A cancelled upload invalidates both new textures and the
        // composited target. Resume only from a complete scene repaint.
        state_->labels.clear();
        state_->images.clear();
        state_->profiles.clear();
        state_->white = {};
        state_->target = {};
        state_->backdrop = {};
        state_->filtered = {};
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
std::string_view Offscreen::driver() const {
    return p_->renderer.driver();
}
} // namespace spiderui

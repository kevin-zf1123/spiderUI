#pragma once
#include <spiderui/ui.hpp>
#include "backdrop.hpp"
#ifdef __APPLE__
#include <dispatch/dispatch.h>
#include <exception>
#include "internal.hpp"
#endif
#include <map>
#include <stdexcept>
#include <algorithm>
#include <cmath>
namespace spiderui::detail {
// Dragging updates values such as angles every frame. A stream of fresh
// numeric labels must not displace the controls of the expanded workspace.
// Pin the most text-heavy layout at this scale, plus the current frame.
// Resizing or replacing the GPU target drops both sets.
template <class Texture> class LabelCache {
    using Key = std::pair<std::string, float>;
    std::map<Key, Texture> rows_;
    std::uint64_t peak_bytes_{};

public:
    Texture& operator[](const Key& key) { return rows_[key]; }
#ifdef __APPLE__
    template<class Upload> void prepare(const Frame& frame, Upload upload) {
        // Only new labels need CPU glyph work. Each Core Text line and
        // bitmap belongs to one job. GPU uploads stay on the encoding thread.
        struct Job {
            const Key* key;
            Texture* entry;
            Picture image;
            std::exception_ptr failure;
        };
        std::vector<Job> jobs;
        for (const auto& d:frame.draws) {
            if (d.kind!=Primitive::Text || d.rect.empty() || d.clip.clipped(frame.viewport).empty())continue;
            auto [it,added]=rows_.try_emplace(Key{d.text,d.font_size*frame.scale});
            if(added)jobs.push_back({&it->first,&it->second,{},{}});
        }
        if(jobs.empty())return;
        auto render=[](void* context,std::size_t i) {
            auto& job=static_cast<Job*>(context)[i];
            try{ job.image=raster_text(job.key->first,job.key->second); }
            catch(...){ job.failure=std::current_exception(); }
        };
        if(jobs.size()==1)render(jobs.data(),0);
        else dispatch_apply_f(jobs.size(),DISPATCH_APPLY_AUTO,jobs.data(),render);
        for (auto& job:jobs) {
            if(job.failure)std::rethrow_exception(job.failure);
            upload(*job.entry,job.image);
        }
    }
#endif
    void finish() {
        std::uint64_t active{};
        for (const auto& [_, entry] : rows_)
            if (entry.used)
                active += entry.cost();
        if (active >= peak_bytes_) {
            peak_bytes_ = active;
            for (auto& [_, entry] : rows_)
                entry.retained = entry.used;
        }
        std::erase_if(rows_, [](const auto& row) { return !row.second.used && !row.second.retained; });
        for (auto& [_, entry] : rows_)
            entry.used = false;
    }
    void clear() {
        rows_.clear();
        peak_bytes_ = 0;
    }
};
// A damage-only frame contains no commands for stationary controls.
// Keep the last complete layout, but release superseded images even
// during a run of partial repaints.
template <class Images, class Labels, class Profiles, class Lens>
void retire_textures(const Frame& frame, Images& images, Labels& labels, Profiles& profiles, Lens lens) {
    const bool complete = frame.damage.size() == 1 && frame.damage.front() == frame.viewport;
    auto missing = [&](const auto& entry) { return !entry.used && (complete || !entry.retained); };
    labels.finish();
    std::erase_if(images, [&](const auto& row) {
        return missing(row.second) || (!row.second.used && row.first.use_count() == 1);
    });
    std::erase_if(profiles, [&](const auto& profile) { return missing(lens(profile)); });
    auto reset = [&](auto& item) {
        if (complete)
            item.retained = item.used;
        item.used = false;
    };
    for (auto& [_, value] : images)
        reset(value);
    for (auto& profile : profiles)
        reset(lens(profile));
}
struct alignas(16) Uniforms {
    std::array<float, 4> box, viewport;
    Color fill, edge;
    std::array<float, 4> shape, lens, fusion;
    Color backing;
    Rect walls;
    std::array<GlassCircle, GlassCluster::batch> circles;
    std::array<float,4> source_x{},source_y{};
};
static_assert(sizeof(Uniforms) == (11 + GlassCluster::batch) * 16);

// Only a full, pixel-aligned opaque background can replace the target load.
inline bool clear_background(const Frame& f) {
    if(f.transparent || f.draws.empty() || f.damage.size()!=1 || f.damage.front()!=f.viewport)return false;
    const auto& d=f.draws.front();
    if(d.kind!=Primitive::Box || d.radius || d.stroke || d.cluster || d.fill.a!=1 ||
       d.transform!=Affine{} || d.rect!=f.viewport || d.clip!=f.viewport ||
       d.weight!=std::array<float,3>{0,0,1} || f.viewport.x || f.viewport.y)return false;
    const auto w=f.viewport.w*f.scale,h=f.viewport.h*f.scale;
    return w==std::round(w) && h==std::round(h);
}
inline bool optical_pipeline(const Draw& d) {
    return d.kind==Primitive::Glass || (d.kind==Primitive::Box && (d.cluster || d.radius || d.stroke));
}
struct ShaderArguments {
    Uniforms fragment;
    std::array<float, 16> geometry;
};
inline ShaderArguments shader_arguments(const Draw& d, Rect r, const Frame& frame) {
    const auto& g = d.glass;
    const auto scale = frame.scale;
    Uniforms params{{r.x, r.y, r.w, r.h},
                    {frame.viewport.w, frame.viewport.h, scale, float(d.kind)},
                    d.fill,
                    d.kind == Primitive::Glass ? Color{.93f, .96f, 1, 1} : d.border,
                    {d.radius, d.kind==Primitive::Glass?g.dispersion:d.stroke, g.bevel, g.frost},
                    {g.caustic, g.highlight, float(g.samples), g.index},
                    {},
                    d.glass_base,
                    {},
                    {}};
    if (d.cluster) {
        params.fusion = {
            float(d.cluster->count), d.cluster->blend, d.cluster->curvature, d.cluster->walls.empty() ? 0.f : 1.f};
        params.walls = d.cluster->walls;
        if (auto& contact = d.cluster->contact) {
            // Tagged union. Preserve uniform size and existing circle capacity.
            params.fusion[0] = -2;
            params.fusion[3] = 0;
            params.circles[0] = d.cluster->circles.front();
            params.circles[1] = {contact->spread, contact->compression.x, contact->compression.y};
        } else if (auto& arc = d.cluster->arc) {
            // The negative count tags the two vec4 arc parameters.
            params.fusion[0] = -1;
            params.circles[0] = {arc->center, arc->radius, arc->width * .5f};
            const auto limit = arc->limit();
            params.circles[1] = {arc->axis(), limit.x, limit.y};
        } else
            params.circles = d.cluster->circles;
    }
    const auto& tr = d.transform;
    const auto origin = tr.map({r.x, r.y});
    std::array<float, 16> vertex{origin.x,    origin.y,      r.w,         r.h,    frame.viewport.w, frame.viewport.h,
                                 scale,       float(d.kind), tr.x.x,      tr.x.y, tr.y.x,           tr.y.y,
                                 d.weight[0], d.weight[1],   d.weight[2], 0};
    if (d.fold[3]) {
        std::ranges::copy(d.fold, vertex.begin() + 12);
        params.fusion = d.fold;
    }
    if (d.color_cube && (d.kind == Primitive::Image || d.kind == Primitive::Multiply)) {
        const auto& atlas = *d.color_cube;
        const auto side = atlas.width / 8;
        if (side < 2 || side * 8 != atlas.width || std::uint64_t((side + 7) / 8) * side != atlas.height)
            throw std::invalid_argument("Invalid color cube atlas");
        params.source_x = {float(side), 1.f / atlas.width, 1.f / atlas.height, 0};
    }
    return {params, vertex};
}
inline void sample_original(Uniforms& u,const SourceMap& source) {
    u.backing=source.background;
    u.source_x=source.x;
    u.source_y=source.y;
}
inline ShaderArguments frost_arguments(const Draw& material,const Frame& frame,bool vertical) {
    Draw filter{};
    filter.glass=material.glass;
    auto result=shader_arguments(filter,frame.viewport,frame);
    result.fragment.viewport[3]=vertical ? 7.f : 6.f;
    // Pack each pair of adjacent Gaussian taps into a single filtered read.
    // Reuse the circle uniforms, which are idle in a blur pass. Oversized
    // kernels keep the analytic shader path.
    auto& u=result.fragment;
    const auto sigma=double(material.glass.frost)*frame.scale/std::sqrt(2.);
    const auto radius=std::ceil(3*sigma);
    u.lens[2]=0;
    if(sigma>0 && radius<=4*GlassCluster::batch) {
        double sum=1;
        int pair=0;
        for(int i=1;i<=int(radius);i+=2) {
            const auto a=std::exp(-double(i*i)/(2*sigma*sigma));
            const auto b=i<radius?std::exp(-double((i+1)*(i+1))/(2*sigma*sigma)):0.;
            const auto weight=a+b;
            if(weight<1.e-12)break;
            const float offset=float(i+b/weight);
            auto& slot=u.circles[pair/2];
            if(pair%2) {slot.radius=offset;slot.opacity=float(weight);}
            else slot.center={offset,float(weight)};
            ++pair;
            sum+=2*weight;
        }
        u.lens[0]=float(1/sum);
        u.lens[2]=float(pair);
    }
    return result;
}
inline ShaderArguments image_blur_arguments(const ImageBlur& blur,bool vertical) {
    Frame grid;
    grid.viewport={0,0,float(blur.width),float(blur.height)};
    Draw material;
    material.glass.frost=vertical?blur.radius.y:blur.radius.x;
    auto result=frost_arguments(material,grid,vertical);
    if(!vertical) {
        result.fragment.backing=blur.background;
        result.fragment.source_x={float(blur.left),float(blur.top),0,0};
    }
    return result;
}
inline void position_label(const Draw& d, Rect& b, float width, float height, float scale) {
    b.w = width / scale;
    b.h = height / scale;
    if (d.align == Align::Right)
        b.x += d.rect.w - b.w;
    if (d.align == Align::Center)
        b.x += (d.rect.w - b.w) * .5f;
    b.y += (d.rect.h - b.h) * .5f;
    b.x = std::round(b.x * scale) / scale;
    b.y = std::round(b.y * scale) / scale;
}
} // namespace spiderui::detail

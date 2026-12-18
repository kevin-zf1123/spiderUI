#pragma once
#include <spiderui/ui.hpp>
#ifdef __APPLE__
#include <dispatch/dispatch.h>
#include <exception>
#include "internal.hpp"
#endif
#include <map>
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
};
static_assert(sizeof(Uniforms) == (9 + GlassCluster::batch) * 16);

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
                    {d.radius, d.stroke, g.bevel, g.frost},
                    {g.caustic, g.highlight, float(g.samples), g.index},
                    {},
                    d.glass_base,
                    {},
                    {}};
    if (d.cluster) {
        params.fusion = {
            float(d.cluster->count), d.cluster->blend, d.cluster->curvature, d.cluster->walls.empty() ? 0.f : 1.f};
        params.walls = d.cluster->walls;
        if (auto& arc = d.cluster->arc) {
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
    const std::array<float, 16> vertex{origin.x,
                                       origin.y,
                                       r.w,
                                       r.h,
                                       frame.viewport.w,
                                       frame.viewport.h,
                                       scale,
                                       float(d.kind),
                                       tr.x.x,
                                       tr.x.y,
                                       tr.y.x,
                                       tr.y.y,
                                       d.weight[0], d.weight[1], d.weight[2], 0};
    return {params, vertex};
}
inline ShaderArguments frost_arguments(const Draw& material,const Frame& frame,bool vertical) {
    Draw filter{};
    filter.glass=material.glass;
    auto result=shader_arguments(filter,frame.viewport,frame);
    result.fragment.viewport[3]=vertical ? 7.f : 6.f;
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

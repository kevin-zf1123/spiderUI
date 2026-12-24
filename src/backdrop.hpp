#pragma once
#include <spiderui/ui.hpp>
#include <algorithm>
#include <cmath>

namespace spiderui::detail {
// A render pass can serve several lenses when no intervening command can
// contribute to the next lens, including the Gaussian's outer rows.
inline Rect optical_bounds(const Draw& d, Rect clip, float reach) {
    const auto broad = clip.inset(-reach);
    if (d.cluster)
        return broad;
    // The rounded wall bends a ray inward. Its horizontal displacement
    // starts within a bevel or corner radius of a vertical wall. Do the
    // same calculation independently for the horizontal walls. A narrow
    // chip may overshoot vertically without sampling far to either side.
    // Intersecting with the clip bound also works for partial panels and
    // fractional layouts where clipping changes a width by one float step.
    const float limit = std::max(d.radius, d.glass.bevel) + reach;
    const float x = std::max(0.f, limit - d.rect.w);
    const float y = std::max(0.f, limit - d.rect.h);
    return broad.clipped({d.rect.x - x, d.rect.y - y, d.rect.w + 2 * x, d.rect.h + 2 * y});
}
inline Rect lens_footprint(const Draw& d, float reach, float scale) {
    const auto bounds = optical_bounds(d, d.clip, reach);
    return bounds.inset(-std::ceil(3 * d.glass.frost / std::sqrt(2.f) + 7 / scale));
}
struct BackdropArea {
    unsigned x{}, y{}, right{}, bottom{}, first_row{}, last_row{};
    Rect reads{};
    bool operator==(const BackdropArea&) const = default;
};
struct BackdropBatch {
    std::size_t first{};
    float frost{};
    std::vector<BackdropArea> areas;
    bool reuse{};
};
// Map device-space rays to a single high-resolution, affine image. The
// color behind its alpha must be known. Any other intervening primitive
// requires an ordered capture of the composited layers.
struct SourceMap {
    std::size_t image{};
    std::array<float,4> x{}, y{};
    Color background;
    Point lower{1,1}, upper{};
    std::size_t filtered{}; // one-based index into the source blur list
    std::size_t deferred{};
    explicit operator bool() const {return image!=0;}
};
inline SourceMap source_map(const Frame& frame,std::size_t index,Rect region) {
    SourceMap map{};
    float transmission=1;
    region=region.clipped(frame.viewport);
    const auto stop=index>256?index-256:0;
    for(auto i=index;i>stop;) {
        const auto& d=frame.draws[--i];
        if(d.clip.clipped(region).empty())continue;
        if(d.clip.clipped(region)!=region || d.cluster || d.rect.empty())return {};
        if(map) {
            if(d.kind!=Primitive::Box || d.radius || d.stroke || d.transform!=Affine{} ||
               d.weight!=std::array<float,3>{0,0,1} || !(d.fill.a>=0 && d.fill.a<=1))return {};
            // A paper shadow, like any flat layer covering every ray, has
            // constant color across this footprint. Composite front to back
            // until a known opaque base terminates the stack.
            const auto weight=transmission*d.fill.a;
            map.background.r+=d.fill.r*weight;
            map.background.g+=d.fill.g*weight;
            map.background.b+=d.fill.b*weight;
            transmission*=1-d.fill.a;
            if(d.fill.a<1)continue;
            map.background.a=-1;
            return map;
        }
        if (!i || d.kind != Primitive::Image || !d.image || d.color_cube || d.fold[3] || d.fill != Color{1, 1, 1, 1} ||
            d.weight != std::array<float, 3>{0, 0, 1} || d.sampling != Sampling::Linear)
            return {};
        const auto& tr=d.transform;
        const auto det=tr.x.x*tr.y.y-tr.x.y*tr.y.x;
        if(!std::isfinite(det)||std::abs(det)<1e-8f)return {};
        auto uv=[&](Point point) {
            auto local=tr.unmap(point);
            return Point{(local.x-d.rect.x)/d.rect.w,(local.y-d.rect.y)/d.rect.h};
        };
        for(float x:{region.x,region.x+region.w})for(float y:{region.y,region.y+region.h}) {
            auto p=uv({x,y});
            if(!(p.x>=0 && p.y>=0 && p.x<=1 && p.y<=1))return {};
            map.lower={std::min(p.x,map.lower.x),std::min(p.y,map.lower.y)};
            map.upper={std::max(p.x,map.upper.x),std::max(p.y,map.upper.y)};
        }
        const auto a=uv({}),b=uv({frame.viewport.w,0}),c=uv({0,frame.viewport.h});
        map.image=i;
        map.x={b.x-a.x,c.x-a.x,a.x,0};
        map.y={b.y-a.y,c.y-a.y,a.y,0};
    }
    return {};
}
// Blur an isolated drawing on its own sample grid. A pan or a moving lens
// only changes the mapping. Zoom, a new image, tint or an intervening layer
// must never borrow a result prepared for a different input.
struct ImageBlur {
    std::size_t image{};
    Point radius;
    Color background;
    unsigned left{},top{},width{},height{};
    friend bool operator==(const ImageBlur&,const ImageBlur&)=default;
};
template<class Texture> class ImageBlurCache {
    struct Entry {
        std::weak_ptr<const Image> source;
        ImageBlur key;
        Texture texture{};
    };
    std::vector<Entry> entries_;
public:
    void clear() { entries_.clear(); }
    Texture& operator[](std::size_t id) {return entries_.at(id-1).texture;}
    template<class Filter>
    void prepare(const Frame& frame,std::span<const ImageBlur> requests,Filter filter) {
        if(requests.empty()) {
            std::erase_if(entries_,[](const auto& entry){return entry.source.expired();});
            return;
        }
        entries_.resize(requests.size());
        for(std::size_t i=0;i<requests.size();++i) {
            auto& entry=entries_[i];
            const auto& request=requests[i];
            const auto& pic=frame.draws[request.image].image;
            if(entry.key==request && entry.source.lock()==pic)continue;
            entry={pic,request,filter(request,pic)};
        }
    }
};
struct StoredDraw {
    Draw draw;
    std::weak_ptr<const Image> image;
    bool had_image;
    explicit StoredDraw(const Draw& d):draw(d),image(d.image),had_image(bool(d.image)) { draw.image.reset(); }
    bool matches(const Draw& d) const {
        if(d.image) {
            if(image.lock()!=d.image)return false;
        } else if(had_image)return false;
        return draw.kind == d.kind && draw.rect == d.rect && draw.clip == d.clip && draw.fill == d.fill &&
               draw.border == d.border && draw.radius == d.radius && draw.stroke == d.stroke &&
               draw.font_size == d.font_size && draw.align == d.align && draw.text == d.text &&
               draw.sampling == d.sampling && draw.transform == d.transform && draw.weight == d.weight &&
               draw.fold == d.fold && draw.color_cube == d.color_cube && draw.color_space == d.color_space &&
               draw.glass == d.glass && draw.glass_base == d.glass_base &&
               (draw.cluster == d.cluster || (draw.cluster && d.cluster && *draw.cluster == *d.cluster));
    }
};
// A host can invalidate the whole window just to change a label, a cursor
// or a single frame number. Compare the final commands (after host color
// transforms), and keep the native surface and all untouched pixels intact.
class DisplayList {
    struct Entry {
        StoredDraw command;
        Rect footprint;
        float margin{};
        Entry(const Draw& d,float scale):command(d) {
            if(d.kind==Primitive::Glass && d.glass_base.a!=1) {
                const auto reach = bake(d.glass, scale).reach;
                footprint = lens_footprint(d, reach, scale);
                margin = reach + std::ceil(3 * d.glass.frost / std::sqrt(2.f) + 7 / scale) + 2 / scale;
            }
        }
    };
    std::vector<Entry> previous_;
    Rect viewport_{};
    float scale_{};
    Frame partial_;
    std::vector<Rect> output_;

public:
    // A moving computed image can be surrounded by dozens of adjacent
    // lenses. Only later draws can depend on its newly computed pixels.
    // Keep the halo for reading separate from the output copied to screen.
    const std::vector<Rect>& output() const { return output_; }
    void reset() {
        previous_.clear();
        partial_.draws.clear();
        output_.clear();
        scale_ = 0;
    }
    const Frame& refine(const Frame& f, bool can_stage = false) {
        partial_.draws.clear();
        output_.clear();
        if(!(f.scale>0) || !std::isfinite(f.scale) || f.transparent || f.damage.size()!=1 || f.damage[0]!=f.viewport ||
           f.draws.empty() || f.draws.size()>4096) {
            reset();
            return f;
        }
        const auto& base=f.draws.front();
        if(base.kind!=Primitive::Box || base.clip!=f.viewport || base.rect!=f.viewport ||
           base.cluster || base.radius || base.stroke || base.fill.a!=1 || base.transform!=Affine{}) {
            reset();
            return f;
        }
        if(scale_!=f.scale || viewport_!=f.viewport || previous_.size()!=f.draws.size()) {
            reset();
            scale_=f.scale;viewport_=f.viewport;
            previous_.reserve(f.draws.size());
            for(auto& d:f.draws)previous_.emplace_back(d,f.scale);
            return f;
        }
        partial_.viewport=f.viewport;
        partial_.scale=f.scale;
        auto& regions=partial_.damage;
        regions.clear();
        const float pixel=1/f.scale;
        auto snapped=[&](Rect r) {
            r=r.clipped(f.viewport);
            if(r.empty())return Rect{};
            const auto x=std::floor(r.x*f.scale)/f.scale;
            const auto y=std::floor(r.y*f.scale)/f.scale;
            return Rect{x,y,std::ceil((r.x+r.w)*f.scale)/f.scale-x,
                            std::ceil((r.y+r.h)*f.scale)/f.scale-y}.clipped(f.viewport);
        };
        // Preserve disjoint input damage. Merging a cursor and an animated
        // panel into one bounding box can repaint every lens between them.
        bool full=false;
        auto add=[&](Rect area) {
            if(full || area.empty())return false;
            for(std::size_t i=0;i<regions.size();) {
                if(regions[i].inset(-pixel).clipped(area).empty()) {++i;continue;}
                const auto combined=regions[i].united(area);
                if(combined==regions[i])return false;
                area=combined;
                regions.erase(regions.begin()+i);
                i=0;
            }
            if(area==f.viewport || regions.size()>=16)full=true;
            else regions.push_back(area);
            return true;
        };
        const bool stage = can_stage && std::ranges::any_of(f.draws, [](const Draw& d) {
                               return d.kind == Primitive::Image && d.image && d.image->compute;
                           });
        for(std::size_t i=0;i<previous_.size();++i) {
            auto& old=previous_[i];
            auto& d=f.draws[i];
            if (old.command.matches(d)) {
                if (stage && old.margin && !regions.empty() && !full) {
                    Rect affected{};
                    for (auto area : regions) {
                        if (area.clipped(old.footprint).empty())
                            continue;
                        auto hit = area.inset(-old.margin).clipped(d.clip);
                        if (!hit.empty())
                            affected = affected.empty() ? hit : affected.united(hit);
                    }
                    if (!affected.empty())
                        add(snapped(affected));
                }
                continue;
            }
            add(snapped(old.command.draw.clip.inset(-pixel)));
            add(snapped(d.clip.inset(-pixel)));
            old=Entry(d,f.scale);
        }
        if(full)return f;
        if(regions.empty())return partial_;
        if (stage) {
            // Walk backwards to find the underlay each draw must see.
            // Earlier commands can cover the halo, but their extra pixels
            // only live in a scratch surface. A lens never reads itself.
            float area = 0;
            for (auto r : regions)
                area += r.w * r.h;
            if (area > f.viewport.w * f.viewport.h * .75f)
                return f;
            output_ = regions;
            for (std::size_t i = f.draws.size(); i-- > 0;) {
                const auto& draw = f.draws[i];
                const auto& saved = previous_[i];
                Rect halo{};
                for (auto r : regions) {
                    const auto clip = r.clipped(draw.clip);
                    if (clip.empty())
                        continue;
                    partial_.draws.push_back(draw);
                    partial_.draws.back().clip = clip;
                    if (saved.margin) {
                        const auto bounds = clip.inset(-saved.margin).clipped(saved.footprint);
                        halo = halo.empty() ? bounds : halo.united(bounds);
                    }
                }
                if (!halo.empty())
                    add(snapped(halo));
                if (full) {
                    output_.clear();
                    partial_.draws.clear();
                    return f;
                }
            }
            std::ranges::reverse(partial_.draws);
            return partial_;
        }
        // Propagate through overlapping optical footprints. Only extend each
        // lens once. A later union can also bring an earlier lens into play.
        bool grew;
        std::size_t passes=0;
        do {
            if(++passes>previous_.size()+1)return f;
            grew=false;
            for(const auto& entry:previous_) {
                const auto area=entry.footprint;
                if(area.empty() || !std::ranges::any_of(regions,[&](Rect r){return !area.clipped(r).empty();}))continue;
                grew|=add(snapped(area));
                if(full)return f;
            }
        } while(grew);
        float pixels=0;
        for(const auto r:regions)pixels+=r.w*r.h;
        if(pixels>=f.viewport.w*f.viewport.h*.8f)return f;
        for(const auto& d:f.draws)for(const auto& changed:regions) {
            auto clip=d.clip.clipped(changed);
            if(clip.empty())continue;
            partial_.draws.push_back(d);
            partial_.draws.back().clip=clip;
        }
        return partial_;
    }
};

class Backdrops {
    std::vector<StoredDraw> inputs_;
    std::vector<BackdropArea> regions_;
    float scale_{},frost_{};
    std::vector<BackdropBatch> batches_;
    std::vector<std::pair<std::size_t,SourceMap>> underlays_;
    std::vector<ImageBlur> blurs_,deferred_;
    std::uint64_t remaining_{};
    std::size_t current_{},underlay_{};

    bool filter_source(const Frame& frame,SourceMap& map,float frost,unsigned w,unsigned h) {
        const auto& d=frame.draws[map.image];
        const auto& tr=d.transform;
        // Separable filtering is valid on orthogonal source axes only.
        if(std::abs(tr.x.x*tr.y.x+tr.x.y*tr.y.y)>1.e-5f)return false;
        const Point radius{frost*d.image->width/(d.rect.w*std::hypot(tr.x.x,tr.x.y)),
                           frost*d.image->height/(d.rect.h*std::hypot(tr.y.x,tr.y.y))};
        // If the projected kernel is narrower than a source texel, use
        // the screen grid so nearest texels don't produce a hard step.
        if(!(radius.x>=1 && radius.y>=1 && radius.x<=24 && radius.y<=24))return false;
        const auto iw=d.image->width,ih=d.image->height;
        ImageBlur request{map.image,radius,map.background,0,0,iw,ih};
        if(std::uint64_t(iw)*ih>std::uint64_t(w)*h) {
            // The bounds include the Gaussian halo and bilinear support.
            // Quantize the origin, not both ends. An extra strip of source
            // texels keeps the extent stable until a pan crosses that strip.
            auto crop=[](unsigned size,float lo,float hi,unsigned& first,unsigned& count) {
                const auto span=(double(hi)-lo)*size+4;
                const auto strip=std::clamp(std::ceil(span/128)*32,32.,128.);
                count=unsigned(std::min(double(size),std::ceil((span+strip)/32)*32));
                const auto origin=std::floor((double(lo)*size-2)/strip)*strip;
                first=unsigned(std::clamp(origin,0.,double(size-count)));
            };
            crop(iw,map.lower.x,map.upper.x,request.left,request.width);
            crop(ih,map.lower.y,map.upper.y,request.top,request.height);
        }
        // Cache pressure must not change pixels. An individual tile too
        // large for a viewport always uses the screen filter. Other tiles
        // can run just before their draw when the retained cache fills up.
        const auto pixels=std::uint64_t(request.width)*request.height;
        if(!pixels || pixels>std::uint64_t(w)*h)return false;
        const auto candidates=std::span(blurs_).first(std::min<std::size_t>(256,blurs_.size()));
        auto found=std::ranges::find(candidates,request);
        if(found!=candidates.end()) {
            map.filtered=std::size_t(found-candidates.begin())+1;
        } else if(pixels<=remaining_) {
            remaining_-=pixels;
            blurs_.push_back(request);
            map.filtered=blurs_.size();
        } else {
            deferred_.push_back(request);
            map.deferred=deferred_.size();
        }
        auto remap=[](auto& row,unsigned size,unsigned origin,unsigned length) {
            if(length==size)return;
            row[0]*=float(size)/length;
            row[1]*=float(size)/length;
            row[2]=float((double(row[2])*size-origin)/length);
        };
        remap(map.x,iw,request.left,request.width);
        remap(map.y,ih,request.top,request.height);
        return true;
    }

    static BackdropArea area(const Draw& d, Rect clip, float scale, unsigned w,unsigned h,float reach) {
        clip = optical_bounds(d, clip, reach);
        constexpr double margin = 2;
        const double halo=std::ceil(3.*d.glass.frost*scale/std::sqrt(2.))+1;
        auto x=std::max(0.,std::floor(double(clip.x)*scale)-margin);
        auto y=std::max(0.,std::floor(double(clip.y)*scale)-margin);
        auto right=std::min<double>(w,std::ceil(double(clip.x+clip.w)*scale)+margin);
        auto bottom=std::min<double>(h,std::ceil(double(clip.y+clip.h)*scale)+margin);
        // Also include the sampling footprint of the bilinear tap at either end.
        const float pad=float((halo+1)/scale);
        Rect sampled{float(x/scale),float(y/scale),float((right-x)/scale),float((bottom-y)/scale)};
        return {unsigned(x),unsigned(y),unsigned(right),unsigned(bottom),
                unsigned(std::max(0.,y-halo)),unsigned(std::min<double>(h,bottom+halo)),sampled.inset(-pad)};
    }
    void remember(const Frame& frame) {
        // There is one backdrop texture. Retain its exact dependencies only
        // for a complete, independent pass. A partial/stacked update invalidates
        // it. Pictures are weak so a detached drawing is never kept alive.
        if(batches_.size()!=1 || frame.transparent || frame.damage.size()!=1 ||
           frame.damage[0]!=frame.viewport || batches_.front().areas.size()>64) {
            reset();
            return;
        }
        auto& batch=batches_.front();
        const auto& base=frame.draws.front();
        if(!batch.first || base.kind!=Primitive::Box || base.clip!=frame.viewport || base.rect!=frame.viewport ||
           base.cluster || base.radius || base.stroke || base.fill.a!=1 || base.transform!=Affine{}) {
            reset();
            return;
        }
        bool hit=scale_==frame.scale && frost_==batch.frost && regions_==batch.areas;
        std::size_t next=0;
        for(std::size_t i=0;i<batch.first;++i) {
            const auto& draw=frame.draws[i];
            if(!std::ranges::any_of(batch.areas,[&](const auto& a){return !a.reads.clipped(draw.clip).empty();}))
                continue;
            if(draw.kind==Primitive::Glass || draw.cluster || next>=128 || draw.text.size()>1024) {
                reset();
                return;
            }
            if(next==inputs_.size()) {
                inputs_.emplace_back(draw);
                hit=false;
            } else if(!inputs_[next].matches(draw)) {
                inputs_[next]=StoredDraw(draw);
                hit=false;
            }
            ++next;
        }
        batch.reuse=hit && next==inputs_.size();
        inputs_.erase(inputs_.begin()+next,inputs_.end());
        scale_=frame.scale;
        frost_=batch.frost;
        regions_=batch.areas;
    }
public:
    void reset() {
        inputs_.clear();
        regions_.clear();
        scale_=0;
    }
    template<class Reach>
    void prepare(const Frame& frame,unsigned width,unsigned height,Reach reach) {
        batches_.clear();
        underlays_.clear();
        blurs_.clear();
        deferred_.clear();
        // The overscan and filter margins can put a set of visible tiles
        // over one screen even when only a fraction of the drawing is used.
        remaining_=2*std::uint64_t(width)*height;
        current_=underlay_=0;
        for(std::size_t i=0;i<frame.draws.size();++i) {
            const auto& d=frame.draws[i];
            if(d.kind!=Primitive::Glass || d.glass_base.a==1)continue;
            const auto clip=d.clip.clipped(frame.viewport);
            if(clip.empty() || d.rect.empty())continue;
            auto region=area(d,clip,frame.scale,width,height,reach(i,d));
            if(auto map=source_map(frame,i,region.reads);map &&
               (!d.glass.frost || (region.reads.clipped(frame.viewport)==region.reads &&
                                    filter_source(frame,map,d.glass.frost,width,height)))) {
                underlays_.emplace_back(i,map);
                continue;
            }
            bool start=batches_.empty() || batches_.back().frost!=d.glass.frost;
            if(!start) {
                // Bound planning time even for a canvas with thousands of objects.
                auto previous=batches_.back().first;
                start=i-previous>256;
                for(;!start && previous<i;++previous)
                    start = !frame.draws[previous]
                                 .clip
                                 .clipped(d.control_glass && frame.draws[batches_.back().first].control_glass
                                              ? clip
                                              : region.reads)
                                 .empty();
            }
            if(start)batches_.push_back({i,d.glass.frost,{},false});
            batches_.back().areas.push_back(region);
        }
        if(!batches_.empty())remember(frame);
    }
    std::span<const ImageBlur> image_blurs() const {return blurs_;}
    const ImageBlur& deferred(std::size_t id) const {return deferred_.at(id-1);}
    bool needs_capture() const {return !batches_.empty();}
    SourceMap underlay(std::size_t draw) {
        if(underlay_==underlays_.size() || underlays_[underlay_].first!=draw)return {};
        return underlays_[underlay_++].second;
    }
    const BackdropBatch* next(std::size_t draw) {
        if(current_==batches_.size() || batches_[current_].first!=draw)return nullptr;
        auto& batch=batches_[current_++];
        return batch.reuse?nullptr:&batch;
    }
};
} // namespace spiderui::detail

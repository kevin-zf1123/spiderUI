#include <spiderui/floating.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <limits>

namespace spiderui {
namespace {
void axis(float& position,float& velocity,float target,float dt) {
    // Exact critically damped response. The frame interval changes the
    // sampling of the trajectory, not the resting position.
    constexpr float rate=23.f;
    const float d=position-target, k=velocity+rate*d, decay=std::exp(-rate*dt);
    position=target+(d+k*dt)*decay;
    velocity=(velocity-rate*k*dt)*decay;
    if(std::abs(position-target)<.05f && std::abs(velocity)<.5f) {
        position=target;velocity=0;
    }
}
}
PopoverPlacement place_popover(Rect anchor,Point desired,Rect viewport,float gap) {
    if (anchor.empty() || viewport.empty() || !std::isfinite(desired.x) || !std::isfinite(desired.y) ||
        desired.x<=0 || desired.y<=0 || !std::isfinite(gap) || gap<0) return {};
    const float bottom=viewport.y+viewport.h;
    const auto below=std::clamp(bottom-anchor.y-anchor.h-gap,0.f,viewport.h);
    const auto above=std::clamp(anchor.y-gap-viewport.y,0.f,viewport.h);
    const bool top=below<desired.y && above>below;
    float width=std::min(viewport.w,desired.x);
    float height=std::min(desired.y,top?above:below);
    if (height<1)height=std::min(desired.y,viewport.h);
    auto x=std::clamp(anchor.x,viewport.x,viewport.x+viewport.w-width);
    auto y=std::clamp(top?anchor.y-gap-height:anchor.y+anchor.h+gap,viewport.y,bottom-height);
    const float inset=std::min(width*.5f,12.f);
    const float tip_x=std::clamp(anchor.x+anchor.w*.5f,x+inset,x+width-inset);
    return {{x,y,width,height},{tip_x,top?y+height+gap:y-gap},top};
}
Point FloatingLayout::avoid(Id id,Rect home,Rect viewport,std::span<const EdgePanel> obstacles,
                            float gap,Id ignore,bool immediate) {
    if(!id || home.empty() || viewport.empty() || !std::isfinite(gap) || gap<0)
        throw std::invalid_argument("Invalid floating layout");
    auto& m=motion_[id];
    auto target=home;
    // Each pass can bring an item into the strip along a perpendicular edge.
    // Opposite edges that leave insufficient room are clipped to the viewport.
    for(std::size_t pass=0;pass<obstacles.size();++pass) {
        const auto before=target;
        for(auto& other:obstacles) {
            if(other.id==id || (ignore && other.id==ignore) || other.bounds.empty())continue;
            auto b=other.bounds.inset(-gap);
            if(target.clipped(b).empty())continue;
            switch(other.edge){
            case DockEdge::Left: target.x=b.x+b.w;break;
            case DockEdge::Right: target.x=b.x-target.w;break;
            case DockEdge::Above: target.y=b.y+b.h;break;
            case DockEdge::Below: target.y=b.y-target.h;break;
            case DockEdge::Tab: break;
            }
            target.x=std::clamp(target.x,viewport.x,std::max(viewport.x,viewport.x+viewport.w-target.w));
            target.y=std::clamp(target.y,viewport.y,std::max(viewport.y,viewport.y+viewport.h-target.h));
        }
        if(before==target)break;
    }
    m.target={target.x-home.x,target.y-home.y};
    return advance(id,0,immediate);
}
Point FloatingLayout::advance(Id id,float dt,bool immediate) {
    if(!std::isfinite(dt)||dt<0)throw std::invalid_argument("Invalid animation time");
    auto it=motion_.find(id);
    if(it==motion_.end())return {};
    auto& m=it->second;
    if(immediate) {m.position=m.target;m.velocity={};}
    else if(dt>0) {
        axis(m.position.x,m.velocity.x,m.target.x,dt);
        axis(m.position.y,m.velocity.y,m.target.y,dt);
    }
    return m.position;
}
bool FloatingLayout::moving(Id id)const {
    auto it=motion_.find(id);
    return it!=motion_.end() && (it->second.position!=it->second.target || it->second.velocity!=Point{});
}
Id FloatingLayout::parent(Id id)const {
    auto it=parents_.find(id);
    return it==parents_.end()?0:it->second;
}
std::optional<ParentChange> FloatingLayout::reparent(Id id,Id target) {
    if(!id)throw std::invalid_argument("Invalid floating child");
    const auto previous=parent(id);
    if(target==previous)return {};
    for(auto p=target;p;p=parent(p))
        if(p==id)throw std::invalid_argument("Floating parent cycle");
    if(target)parents_[id]=target;
    else parents_.erase(id);
    return ParentChange{id,previous,target};
}
std::optional<ParentChange> FloatingLayout::drop(Id child,Point at,std::span<const AttachmentSite> sites) {
    float best=std::numeric_limits<float>::max();
    Id target=0;
    for(auto& s:sites) {
        if(!s.parent || s.parent==child || !std::isfinite(s.radius) || s.radius<=0)continue;
        float d=std::hypot(at.x-s.center.x,at.y-s.center.y);
        if(d<=s.radius && d<best){best=d;target=s.parent;}
    }
    return reparent(child,target);
}
void FloatingLayout::forget(Id id) {
    motion_.erase(id);
    std::erase_if(parents_,[id](auto& p){return p.first==id||p.second==id;});
}
} // namespace spiderui

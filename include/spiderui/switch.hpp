#pragma once
#include "ui.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace spiderui {

// One instance per visible switch. Values are segment indices. An unlabeled
// binary switch toggles on tap; a segmented switch selects the tapped caption.
// Dragging only previews a value. The host applies the result of release.
class Switch {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    enum class Style { Toggle, Segments };
    struct Metrics {
        Rect track, thumb;
        float start{}, pitch{};
    };
    void configure(std::size_t count, std::size_t selected, Style style, bool reduced = false) {
        if (!count || selected >= count || (style == Style::Toggle && count != 2))
            throw std::invalid_argument("Invalid switch selection");
        if (count_ != count || style_ != style || reduced || (pressed_ && selected != selected_)) {
            pos_ = float(selected);
            scale_ = pulse_ = 0;
            pressed_ = dragged_ = false;
            last_ = {};
        }
        count_ = count;
        selected_ = selected;
        style_ = style;
        reduced_ = reduced;
    }
    float position() const { return pos_; }
    float expansion() const { return scale_; }
    bool pressed() const { return pressed_; }
    bool moving() const {
        return pulse_ > 0 || scale_ != float(pressed_ && !reduced_) || (!pressed_ && pos_ != float(selected_));
    }
    Metrics geometry(Rect box) const {
        const float h = std::max(1.f, box.h - 6);
        Rect rail{box.x+1,box.y+(box.h-h)*.5f,std::max(1.f,box.w-2),h};
        const auto span = style_ == Style::Segments ? rail.w / float(count_) : std::min(rail.w*.625f,h*1.52f);
        const auto pitch = count_ > 1 ? std::max(0.f,rail.w-span)/float(count_-1) : 0;
        const auto centre = rail.x+span*.5f;
        const auto gain = std::min(1.f,scale_);
        const bool toggle=style_==Style::Toggle;
        const auto dh = std::min(toggle?10.f:7.f,h*(toggle?.42f:.33f))*gain;
        const auto width = std::clamp(span-4+std::min(toggle?16.f:9.f,span*(toggle?.42f:.24f))*gain,1.f,std::max(1.f,box.w));
        const auto height = std::clamp(h-4+dh,1.f,std::max(1.f,box.h));
        const auto x = std::clamp(centre+pos_*pitch-width*.5f,box.x,box.x+std::max(0.f,box.w-width));
        return {rail,{x,box.y+(box.h-height)*.5f,width,height},centre,pitch};
    }
    // Advance using monotonic time. A quick tap still has a visible pressure
    // pulse if press and release occurred between two display refreshes.
    bool advance(Time now) {
        const auto previous = std::pair{pos_,scale_};
        auto dt = last_ == Time{} ? 0.f : std::chrono::duration<float>(now-last_).count();
        last_ = now;
        dt = std::clamp(dt,0.f,.25f);
        auto approach = [dt](float x,float goal,float rate) {
            if (std::abs(x-goal)<.001f || dt>=.25f) return goal;
            return std::lerp(x,goal,-std::expm1(-rate*dt));
        };
        pulse_ = std::max(0.f,pulse_-dt);
        scale_ = reduced_ ? 0 : approach(scale_,pressed_ || pulse_>0 ? 1.f : 0.f,pressed_?42.f:28.f);
        if (!pressed_) pos_ = reduced_ ? float(selected_) : approach(pos_,float(selected_),29.f);
        return previous!=std::pair{pos_,scale_};
    }
    void cancel() {
        pressed_ = dragged_ = false;
        pulse_=0;
        if (reduced_) pos_=float(selected_);
    }
    std::optional<std::size_t> input(const Event& e,Rect bounds,Time now = Clock::now()) {
        if (e.type==Input::Cancel || e.type==Input::WindowBlur || e.type==Input::Blur) {
            cancel();
            return {};
        }
        if (!count_ || bounds.empty()) return {};
        if (e.type==Input::KeyDown) {
            if (e.repeat) return {};
            auto next=selected_;
            if(e.key==Key::Left || e.key==Key::Down) {if(next)--next;}
            else if(e.key==Key::Right || e.key==Key::Up)next=std::min(count_-1,next+1);
            else if(e.key==Key::Space || e.key==Key::Return)next=(next+1)%count_;
            else return {};
            last_=now;
            if(!reduced_)pulse_=.065f;
            return next;
        }
        if(!std::isfinite(e.position.x) || !std::isfinite(e.position.y))return {};
        const auto metrics=geometry(bounds);
        auto at=[&](float x) {
            return std::clamp((x-metrics.start)/std::max(1.f,metrics.pitch),0.f,float(count_-1));
        };
        if (e.type==Input::Down) {
            if (!bounds.contains(e.position) || (e.device==Device::Mouse && e.button>1))return {};
            pressed_=true;
            dragged_=false;
            down_=e.position;
            grab_=metrics.thumb.contains(down_)?pos_:at(down_.x);
            last_=now;
            pulse_=reduced_?0.f:.075f;
            return {};
        }
        if (!pressed_ || (e.type!=Input::Move && e.type!=Input::Up)) return {};
        const auto dx=e.position.x-down_.x;
        dragged_ |= std::abs(dx)>=3;
        if(dragged_)pos_=std::clamp(grab_+dx/std::max(1.f,metrics.pitch),0.f,float(count_-1));
        if(e.type!=Input::Up)return {};
        const bool inside=dragged_ ? (e.position.y>=bounds.y-bounds.h && e.position.y<=bounds.y+2*bounds.h)
                                   : bounds.contains(e.position);
        pressed_=false;
        if(!inside){cancel();return {};}
        if(!reduced_)pulse_=std::max(pulse_,.045f);
        if(!dragged_ && style_==Style::Toggle)return 1-selected_;
        return std::size_t(std::round(dragged_?pos_:at(e.position.x)));
    }
    // The host paints captions/icons over this shared track. No glass is
    // sampled when the caller passes a null optics pointer.
    void paint(Painter& p, Rect area, const Palette& theme, const Glass* optics, bool enabled=true,
               bool show_marks=true) const {
        if(area.empty() || !count_)return;
        const auto m=geometry(area);
        const bool binary=style_==Style::Toggle;
        const float amount=binary?std::clamp(pos_,0.f,1.f):0.f;
        const float gain=std::clamp(scale_,0.f,1.f);
        const bool dark=theme.background.r<.5f;
        const float alpha=enabled?1.f:.42f;
        const auto base=binary?Color::rgb(dark?0x48494e:0xdadadc):theme.background;
        const auto on = theme.accent;
        Color rail{std::lerp(base.r,on.r,amount),std::lerp(base.g,on.g,amount),
                   std::lerp(base.b,on.b,amount),alpha};
        if (optics)
            p.control(m.track, rail, m.track.h * .5f, binary && amount > .01f, theme.edge, binary ? 0.f : .65f);
        else
            p.box(m.track, rail, m.track.h * .5f, theme.edge, binary ? 0.f : 1.f);
        if(binary && show_marks && m.track.w>=m.track.h*1.45f) {
            const auto cy=m.track.y+m.track.h*.5f;
            const auto x=m.track.w*.19f;
            const auto size=m.track.h*.24f;
            p.box({m.track.x+m.track.w-x-size*.5f,cy-size*.5f,size,size},Color::rgb(0,0),size*.5f,
                  Color::rgb(dark?0xd7d9df:0x909094,.83f*alpha*(1-amount)),std::max(1.f,size*.23f));
            const auto width=std::max(1.25f,m.track.h*.085f);
            p.box({m.track.x+x-width*.5f,cy-size*.75f,width,size*1.5f},
                  Color::rgb(0xffffff,alpha*amount),width*.5f);
        }
        const float radius=m.thumb.h*.5f;
        if(binary) {
            // The hit box stays fixed while the held thumb expands into a
            // clear lens. Draw the resting thumb without a backdrop pass.
            auto shadow=m.thumb.inset(-.8f);
            shadow.y+=.9f;
            p.box(shadow,Color::rgb(0,.12f*alpha*(1-gain)),radius+.8f);
        }
        auto handle=binary?Color::rgb(0xffffff):theme.accent;
        handle.a=alpha*(binary?1-.89f*gain:.88f-.28f*gain);
        if (optics && !binary && p.has_material()) {
            handle.a = alpha;
            p.control(m.thumb, handle, radius, true);
        } else if (optics && (!binary || gain > .015f)) {
            auto lens=*optics;
            lens.bevel=std::min(lens.bevel,radius*.65f);
            lens.thickness=std::min(lens.thickness,radius*.97f);
            lens.distance=std::min(lens.distance,radius*.22f);
            lens.frost=std::min(binary?.65f:1.4f,lens.frost);
            p.glass(m.thumb,handle,radius,lens);
            p.box(m.thumb,Color::rgb(0,0),radius,Color::rgb(0xffffff,alpha*(.48f+.35f*gain)),1);
        } else {
            if(!optics)handle.a=alpha;
            p.box(m.thumb,handle,radius,binary?Color::rgb(0xffffff,.8f*alpha):theme.edge,1);
        }
    }
private:
    Style style_{Style::Segments};
    std::size_t count_{},selected_{};
    Point down_{};
    float pos_{},scale_{},pulse_{},grab_{};
    bool pressed_{}, dragged_{}, reduced_{};
    Time last_{};
};

} // namespace spiderui

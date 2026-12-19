#include <spiderui/floating.hpp>
#include <stdexcept>
#include <array>
using namespace spiderui;
namespace {
void check(bool condition,const char* message){
    if(!condition)throw std::runtime_error(message);
}
}
int main() {
    auto p=place_popover({242,220,40,20},{154,110},{12,30,280,220});
    check(p.above && p.body==Rect{138,103,154,110} && p.tip==Point{262,220},"anchored bottom-right popup");
    auto below=place_popover({12,30,50,20},{600,100},{12,30,280,220});
    check(!below.above && below.body==Rect{12,57,280,100} && below.tip==Point{37,50},"wide popup clipped anchor");
    FloatingLayout layout;
    Rect screen{0,0,800,600};
    std::array strips{EdgePanel{7,{0,0,110,600},DockEdge::Left},
                      EdgePanel{8,{0,500,800,100},DockEdge::Below}};
    Rect anchor{18,482,68,68};
    layout.avoid(1,anchor,screen,strips,6);
    auto first=layout.advance(1,.016f);
    check(first.x>0 && first.y<0 && layout.moving(1),"corner did not move inward");
    for(int i=0;i<90;++i)layout.advance(1,.016f);
    check(layout.advance(1,0)==Point{98,-56},"wrong separation");
    check(layout.avoid(2,{453,109,80,80},screen,strips,6)==Point{},"unrelated view moved");
    layout.avoid(1,anchor,screen,{},6);
    for(int i=0;i<90;++i)layout.advance(1,.016f);
    check(!layout.moving(1)&&layout.advance(1,0)==Point{},"failed to return to anchor");
    std::array windows{EdgePanel{9,{260,100,320,280}}, EdgePanel{12,{550,160,200,110}},
                       EdgePanel{13,{285,150,84,84}}};
    auto settled=layout.arrange(screen,windows,6,true);
    check(settled[0].bounds==windows[0].bounds && settled[1].bounds.x==586 &&
          settled[2].bounds.x==170 && !settled[2].bounds.clipped(settled[1].bounds).w,
          "floating window did not push both neighbors away");
    check(layout.arrange(screen,windows,6,true)[1].bounds==settled[1].bounds,"floating panels drifted");
    layout.arrange(screen,std::span(windows).subspan(1),6,false);
    check(layout.moving(12),"dismissal did not release displaced panel");
    for(int i=0;i<70;++i)layout.advance(12,.016f);
    check(layout.displacement(12)==Point{},"panel did not return home");
    std::array crowded{EdgePanel{19,{0,0,700,550}}};
    auto constrained=layout.avoid(20,{20,20,150,150},screen,crowded,6,0,true);
    check(constrained.x==630 && constrained.y==430,"crowded fallback obscured a reachable corner");
    std::array sites{AttachmentSite{10,{18,40},45},AttachmentSite{11,{46,40},32}};
    auto change=layout.drop(4,{38,40},sites);
    check(change&&change->parent==11&&change->previous==0,"nearest parent");
    bool cycle=false;
    try {layout.reparent(11,4);} catch(const std::invalid_argument&) {cycle=true;}
    check(cycle&&layout.parent(4)==11&&layout.parent(11)==0,"parent cycle");
    check(!layout.drop(4,{36,41},sites),"spurious transition");
    check(layout.drop(4,{98,56},sites)->previous==11&&layout.parent(4)==0,"detach");
    Scene scene;
    scene.resize(400,300);
    scene.prefer_pen(true);
    std::vector<Input> finger,pen;
    Widget w{1,0,Kind::Canvas,{0,0,90,90}};
    w.independent_touch=true;
    w.on_event=[&](auto&,Id,const Event& event){finger.push_back(event.type);};
    scene.put(w);
    Widget paper{2,0,Kind::Canvas,{100,0,300,300}};
    paper.on_event=[&](auto&,Id,const Event& e){
        if(e.type==Input::Down||e.type==Input::Up||e.type==Input::Cancel||e.type==Input::Move)
            pen.push_back(e.type);
    };
    scene.put(paper);
    Event a{Input::Down,Device::Touch,33},b{Input::Down,Device::Pen,2};
    a.position={26,24}; b.position={156,227};
    a.button=b.button=1;
    scene.dispatch(a);
    a.type=Input::Move;a.position={139,75};scene.dispatch(a);
    scene.dispatch(b);
    check(scene.captured()==2,"pen did not capture paper");
    a.type=Input::Up;scene.dispatch(a);
    check(scene.captured()==2,"touch up cancelled the drawing");
    b.type=Input::Move;scene.dispatch(b);b.type=Input::Up;scene.dispatch(b);
    std::vector<Input> trace{Input::Down,Input::Move,Input::Up};
    check(finger==trace && pen==trace && !scene.contacts_active(),"interleaved contact sequence");
    a.type=Input::Down;a.position={25,20};scene.dispatch(a);
    scene.remove(1);
    check(finger.back()==Input::Cancel && !scene.contacts_active(),"touch remained captured");
}

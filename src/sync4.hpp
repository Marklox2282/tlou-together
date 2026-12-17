#pragma once
#include "net/protocol.hpp"
#include "game/hero.hpp"
#include <array>
#include <cmath>
#include <algorithm>

namespace sync4 {
using Point = std::array<float,3>;
using Quat = std::array<float,4>;
// A zero quaternion means no usable orientation. Keep valid positions independently.
inline Quat normalized(Quat q) {
    float n=0;
    for(float x:q) n+=x*x;
    if(!std::isfinite(n) || n<0.5f || n>1.5f) return {};
    for(float& x:q) x/=std::sqrt(n);
    return q;
}
inline Quat blend(Quat a,Quat b,float t) {
    a=normalized(a); b=normalized(b);
    if(a==Quat{} || b==Quat{}) return b;
    float dot=0;
    for(int i=0;i<4;++i) dot+=a[i]*b[i];
    for(int i=0;i<4;++i) a[i]=std::lerp(a[i],dot<0?-b[i]:b[i],t);
    return normalized(a);
}
struct Frame {
    uint64_t chapter{}, task{};
    std::string hero;
    bool active{}, cinema{}, located{};
    Point point{};
    Quat rotation{};
};
inline net::Packet encode(const Frame& f) {
    net::Packet p{};
    p.type=net::kState;
    p.chapterNode=f.chapter;
    p.chapterTask=f.task;
    net::SetText(p,f.hero);
    p.flags=(f.active?1:0)|(f.cinema?2:0)|(f.located?4:0);
    std::copy_n(f.point.begin(),3,p.pos);
    auto q=normalized(f.rotation);
    std::copy_n(q.begin(),4,p.rot);
    return p;
}
inline Frame decode(const net::Packet& p) {
    return {p.chapterNode,p.chapterTask,net::GetText(p),bool(p.flags&1),
        bool(p.flags&2),bool(p.flags&4),{p.pos[0],p.pos[1],p.pos[2]},
        normalized({p.rot[0],p.rot[1],p.rot[2],p.rot[3]})};
}
enum class Mode { waiting, cinematic, chapterMismatch, heroMismatch, tracking };
struct View { Mode mode; Point pos{}; Quat rotation{}; };
class Track {
    Frame last{}, previous{};
    uint64_t at{}, before{};
    static bool valid(const Frame& f) {
        return f.active && !f.cinema && f.chapter && hero::IsPlayable(f.hero) && f.located &&
            std::all_of(f.point.begin(),f.point.end(),[](float n){return std::isfinite(n);});
    }
public:
    void accept(Frame f,uint64_t now) {
        previous=last;
        before=at;
        last=std::move(f);
        at=now;
    }
    View sample(const Frame& local,uint64_t now) const {
        if(!local.active || !last.active || now-at>750) return {Mode::waiting};
        if(local.cinema || last.cinema) return {Mode::cinematic};
        if(!valid(local) || !valid(last)) return {Mode::waiting};
        if(local.chapter!=last.chapter) return {Mode::chapterMismatch};
        if(local.hero!=last.hero) return {Mode::heroMismatch};
        View v{Mode::tracking,last.point,normalized(last.rotation)};
        if(!valid(previous) || previous.chapter!=last.chapter || previous.hero!=last.hero ||
           at<=before || at-before>200) return v;
        float distance2=0;
        for(int i=0;i<3;++i) {
            float d=last.point[i]-previous.point[i];
            distance2+=d*d;
        }
        if(distance2>25) return v;
        float t=(std::min)(1.f,float(now-at)/float(at-before));
        v.rotation=blend(previous.rotation,last.rotation,t);
        for(int i=0;i<3;++i) v.pos[i]=std::lerp(previous.point[i],last.point[i],t);
        return v;
    }
};
}


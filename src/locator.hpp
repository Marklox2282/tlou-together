#pragma once
#include "sync4.hpp"
#include <deque>
#include <optional>
#include <cstdio>

namespace locator {
using namespace sync4;
using Rotation = std::array<float,4>;
struct Target {
    Mode mode=Mode::waiting;
    Point from{}, to{};
    bool solo=false;
    uint64_t sampled=0;
};

// Local-only delayed partner. Never feed a replay into the outgoing link.
class Echo {
    struct Item { uint64_t when; Frame frame; };
    std::deque<Item> history;
    Track track;
public:
    void reset() { history.clear(); track={}; }
    View tick(const Frame& f,uint64_t now) {
        if (!f.active || !f.located || f.cinema || !f.chapter || !hero::IsPlayable(f.hero)) {
            reset();
            return {Mode::waiting};
        }
        if (!history.empty()) {
            auto& tail=history.back();
            if (tail.frame.chapter!=f.chapter || tail.frame.hero!=f.hero || now-tail.when>250) reset();
        }
        if (history.empty() || now-history.back().when>=50)
            history.push_back({now,decode(encode(f))});
        while (!history.empty() && now-history.front().when>=3000) {
            track.accept(history.front().frame,history.front().when+3000);
            history.pop_front();
        }
        return track.sample(f,now);
    }
};

// Horizontal bearing relative to the camera. Engine uses +Y up and +Z forward.
inline int sector(float x,float z,Rotation q) {
    float norm=0;
    for(float v:q) norm+=v*v;
    if(!std::isfinite(norm) || norm<0.9f || norm>1.1f) return -1;
    float fx=2*(q[0]*q[2]+q[3]*q[1])/norm;
    float fz=1-2*(q[0]*q[0]+q[1]*q[1])/norm;
    if(fx*fx+fz*fz<0.01f || !std::isfinite(x) || !std::isfinite(z)) return -1;
    float angle=std::atan2(x*fz-z*fx,x*fx+z*fz);
    return (int(std::round(angle*4/3.14159265f))+8)%8;
}
inline std::string label(const Target& t,Rotation q,bool ru,uint64_t now) {
    if(now-t.sampled>500) return {};
    if(t.mode==Mode::chapterMismatch) return ru?"Напарник в другой главе":"Partner in a different chapter";
    if(t.mode==Mode::heroMismatch) return ru?"У напарника другой герой":"Different hero";
    if(t.mode!=Mode::tracking) return {};
    float x=t.to[0]-t.from[0], y=t.to[1]-t.from[1], z=t.to[2]-t.from[2];
    float d=std::hypot(x,y,z);
    if(!std::isfinite(d) || d>100000) return {};
    constexpr const char* en[]={"ahead","ahead right","right","behind right","behind","behind left","left","ahead left"};
    constexpr const char* rs[]={"впереди","впереди справа","справа","сзади справа","сзади","сзади слева","слева","впереди слева"};
    int i=sector(x,z,q);
    const char* bearing=d<1 ? (ru?"рядом":"nearby") :
        std::hypot(x,z)<0.5f || i<0 ? "" : (ru?rs[i]:en[i]);
    const char* height=y>1.8f ? (ru?" выше":" above") : y< -1.8f ? (ru?" ниже":" below") : "";
    const char* name=t.solo?(ru?"След":"Trail"):(ru?"Напарник":"Partner");
    char buf[192];
    std::snprintf(buf,sizeof(buf),"%s  %.1f %s  %s%s",name,d,ru?"м":"m",bearing,height);
    return buf;
}
}

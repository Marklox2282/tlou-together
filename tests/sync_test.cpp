#include "sync4.hpp"
#include <cstdio>
using namespace sync4;
#define CHECK(x) if(!(x)){printf("failure at line %d\n",__LINE__);return 1;}
int main(){
    Frame a{0xDE7691A12478ABB6ULL,0x5402ED6AC2A9EE91ULL,"joel",true,false,true,{-318,-22,60}};
    a.rotation={0,0,0,1};
    CHECK(decode(encode(a)).rotation==a.rotation)
    CHECK(blend(a.rotation,{0,0,0,-1},0.5f)==a.rotation)
    CHECK(normalized({NAN,1,2,3})==Quat{})
    auto half=blend(a.rotation,{0,1,0,0},0.5f);
    CHECK(std::abs(half[1]-0.70710678f)<0.0001f)
    Track t;
    CHECK(t.sample(a,10).mode==Mode::waiting)
    t.accept(decode(encode(a)),100);
    auto b=a;
    b.task=0x32AB6A0AE4179BE0ULL;
    b.point[0]+=2;
    t.accept(decode(encode(b)),150);
    CHECK(t.sample(a,175).pos[0]==-317)
    CHECK(t.sample(a,901).mode==Mode::waiting)
    b.chapter++;
    t.accept(b,950);
    CHECK(t.sample(a,950).mode==Mode::chapterMismatch)
    b=a; b.hero="ellie";
    t.accept(b,1000);
    CHECK(t.sample(a,1000).mode==Mode::heroMismatch)
    b.cinema=true;
    t.accept(b,1050);
    CHECK(t.sample(a,1050).mode==Mode::cinematic)
    b=a; b.point[1]=NAN;
    t.accept(b,1100);
    CHECK(t.sample(a,1100).mode==Mode::waiting)
    t.accept(a,1150);
    b=a; b.point[1]=100;
    t.accept(b,1200);
    CHECK(t.sample(a,1201).pos[1]==100)
    a.active=false;
    CHECK(t.sample(a,1210).mode==Mode::waiting)
}

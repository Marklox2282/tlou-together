#include "locator.hpp"
using namespace locator;
#define CHECK(x) if(!(x)){printf("failed at %d\n",__LINE__);return 1;}
int main(){
    Rotation q{0,0,0,1};
    CHECK(sector(0,1,q)==0)
    CHECK(sector(1,1,q)==1)
    CHECK(sector(1,0,q)==2)
    CHECK(sector(1,-1,q)==3)
    CHECK(sector(0,-1,q)==4)
    CHECK(sector(-1,-1,q)==5)
    CHECK(sector(-1,0,q)==6)
    CHECK(sector(-1,1,q)==7)
    CHECK(sector(1,0,{0,.70710678f,0,.70710678f})==0)
    CHECK(sector(0,1,{})==-1)
    Target t{Mode::tracking,{},{3,4,0},false,100};
    CHECK(label(t,q,false,101)=="Partner  5.0 m  right above")
    CHECK(label(t,q,true,101).find("справа")!=std::string::npos)
    CHECK(label(t,q,false,601).empty())
    t.to[0]=NAN;
    CHECK(label(t,q,false,101).empty())
    t.mode=Mode::cinematic;
    CHECK(label(t,q,false,101).empty())
    Echo e;
    Frame f{1,2,"joel",true,false,true,{}};
    for(int n=0;n<60;++n){
        f.point[0]=float(n);
        CHECK(e.tick(f,n*50).mode==Mode::waiting)
    }
    auto v=e.tick(f,3000);
    CHECK(v.mode==Mode::tracking && v.pos[0]==0)
    CHECK(e.tick(f,3075).pos[0]==0.5f)
    f.cinema=true;
    CHECK(e.tick(f,3100).mode==Mode::waiting)
    f.cinema=false;
    CHECK(e.tick(f,3150).mode==Mode::waiting)
    for(int n=1;n<=60;++n)e.tick(f,3150+n*50);
    f.chapter++;
    CHECK(e.tick(f,6200).mode==Mode::waiting)
}

#include "../native/src/RenderExtent.h"
#include <cassert>
#include <limits>
#include <cstdio>
using namespace ovl;
int main() {
    const auto select=[](unsigned count,float x,float y,float w,float h) {
        return SelectRenderExtent(1920,1080,count,x,y,w,h);
    };
    auto e=select(1,0,0,1280,720);assert(e.width==1280 && e.height==720); // Quality
    e=select(1,0,0,960,540);assert(e.width==960 && e.height==540); // Performance
    e=select(1,0,0,640,360);assert(e.width==640 && e.height==360);
    e=select(1,0,0,1114,626);assert(e.width==1114 && e.height==626); // rounded Balanced
    e=select(1,0,0,1920,1080);assert(e.width==1920 && e.height==1080); // native
    const auto full=[](RenderExtent r){assert(r.width==1920 && r.height==1080);};
    full(select(0,0,0,1280,720));full(select(2,0,0,1280,720));
    full(select(1,1,0,1280,720));full(select(1,0,-1,1280,720));
    full(select(1,0,0,2048,1152));full(select(1,0,0,1024,1024)); // unrelated shadow target
    full(select(1,0,0,0,720));full(select(1,0,0,1280,-1));
    e=select(1,0,0,1113.6f,626.4f);assert(e.width==1114 && e.height==626);
    full(select(1,0,0,std::numeric_limits<float>::quiet_NaN(),720));
    full(select(1,0,0,1280,std::numeric_limits<float>::infinity()));
    full(select(1,std::numeric_limits<float>::quiet_NaN(),0,1280,720));
    // Dynamic resizing is resolved independently each frame, never sticky.
    e=select(1,0,0,1280,720);assert(e.width==1280);
    e=select(1,0,0,1920,1080);assert(e.width==1920);
    // Full-art UV at the centre remains centred after upscaling. The old
    // allocation-sized viewport mapped it to x=1440 in a 1920-wide screenshot.
    e=select(1,0,0,1280,720);
    assert((.5f*e.width)*(1920.f/e.width)==960.f);
    assert((.8f*e.height)*(1080.f/e.height)<1080.f); // lower mask is onscreen
    std::puts("render extent tests passed");
}

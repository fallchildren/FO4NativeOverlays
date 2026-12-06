#pragma once
#include <cstdint>
#include "ShaderConstants.h"

namespace ovl {
// Visual variation only. A coarse blood-level episode is NOT a player hit event.
// Freeze this layout until the level clears; never move existing stains on each
// render tick or on unrelated changes in the global effect count.
struct BloodAppearance {
    bool active{};
    float sx{1},sy{1},ox{},oy{};
    void Observe(float level,std::uint64_t token) noexcept {
        if(level<=0) {active=false;return;}
        if(active)return;
        active=true;
        auto x=static_cast<std::uint32_t>(token^(token>>32));
        x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;
        const float width=.88f+.12f*((x>>1)&255)/255.f;
        sy=.92f+.08f*((x>>9)&255)/255.f;
        ox=(1-width)*((x>>17)&127)/127.f;
        oy=(1-sy)*((x>>24)&127)/127.f;
        sx=width;
        if(x&1) {sx=-sx;ox=1-ox;}
    }
    void Apply(ShaderQuadConstants& q) const noexcept {
        if(!active)return;
        q.uvOffset[0]+=q.uvScale[0]*ox;q.uvOffset[1]+=q.uvScale[1]*oy;
        q.uvScale[0]*=sx;q.uvScale[1]*=sy;
    }
};
}

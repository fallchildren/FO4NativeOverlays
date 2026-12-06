#pragma once
#include "Overlay.h"
#include "ShaderConstants.h"
#include <algorithm>
namespace ovl {
// Negative wet.w is exclusive to blood; positive values are existing material
// lighting overrides, and glass retains its original wetness/time parameters.
inline void ConfigureBloodFlow(const Layer& layer,float factor,bool mapped,ShaderQuadConstants& q,bool masked=false) noexcept
{
    const auto& blood=layer.blood;
    if(!blood.enabled || !blood.flow)return;
    q.wet[0]=1.f;q.wet[1]=blood.flowSpeed;
    q.wet[2]=std::clamp(factor/std::max(blood.maxOpacity,1e-3f),0.f,1.f);
    q.wet[3]=mapped?-2.f:-1.f;
    q.surface[2]=masked?-1.f:1.f; // blood-only authored t1 support, never roughness
    // Unlit blood owns this otherwise-unused RGB. Encoded author colour is
    // converted by the ordinary artwork path once, before premultiplication.
    for(unsigned c=0;c<3;++c)q.interiorAmbient[c]=blood.color[c];
}
}

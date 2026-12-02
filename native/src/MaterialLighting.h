#pragma once
#include "ShaderConstants.h"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace ovl {
// Normal-lit use of existing, otherwise rain-only Quad components. No new
// buffer/binding or preset opt-in. Glass/unlit constants are never rewritten.
inline void ConfigureMaterialLighting(ShaderQuadConstants& q,const float (&manual)[3],bool ambientOverride) noexcept {
    if(q.surface[0]<.5f || q.glass[0]>.5f)return;
    for(unsigned c=0;c<3;++c)q.wet[c]=std::isfinite(manual[c])?std::clamp(manual[c],0.f,4.f):0.f;
    q.wet[3]=1.f;
    q.interiorAmbient[3]=ambientOverride?1.f:0.f;
}
// Optional reflections yield to existing DDS and optical-scene allocations.
// Avoid overflow/underflow even for a malformed allocation request.
inline bool MaterialSceneMustYield(std::size_t resident,std::size_t incoming,std::size_t limit) noexcept {
    return resident>limit || incoming>limit-resident;
}
struct MaterialProjection {
    float scale[2]{},offset[2]{};
    bool valid{};
};
// NiCamera worldToCam is homogeneous world->clip, not a view rotation. Obtain
// its direction-only projection in the verified right/up/forward camera basis.
// Translation cancels (w=0). This supports off-centre perspective and rejects
// orthographic, mirrored, cross-coupled and malformed matrices independently of
// ambient/light capture. It does not substitute the player's configured FOV.
inline MaterialProjection BuildMaterialProjection(const float (&rows)[3][3],const float (&clip)[4][4]) noexcept {
    MaterialProjection p;
    for(const auto& row:rows) {
        float length=0;for(float v:row){if(!std::isfinite(v) || std::abs(v)>1.001f)return p;length+=v*v;}
        if(std::abs(length-1.f)>.01f)return p;
    }
    for(const auto& row:clip)for(float v:row)if(!std::isfinite(v))return p;
    const auto dot=[&](unsigned m,unsigned r){float v=0;for(unsigned c=0;c<3;++c)v+=clip[m][c]*rows[r][c];return v;};
    const float w=dot(3,0);
    if(!std::isfinite(w) || !(w>1e-5f) || std::abs(dot(3,1))>w*.005f || std::abs(dot(3,2))>w*.005f)return p;
    const float x=dot(0,2)/w,y=dot(1,1)/w;
    if(!std::isfinite(x) || !std::isfinite(y) || x<.1f || x>16.f || y<.1f || y>16.f ||
        std::abs(dot(0,1)/w)>x*.005f || std::abs(dot(1,2)/w)>y*.005f)return p;
    p.scale[0]=x;p.scale[1]=y;p.offset[0]=dot(0,0)/w;p.offset[1]=dot(1,0)/w;
    if(std::abs(p.offset[0])>.5f || std::abs(p.offset[1])>.5f)return {};
    p.valid=true;return p;
}
// Camera view reconstruction is independent of scene-copy/lighting permissions.
// Tag 2 adds perspective view vectors; tag 1 retains the parallel fallback.
inline void ConfigureMaterialView(ShaderQuadConstants& q,const MaterialProjection& p) noexcept {
    if(!p.valid || q.surface[0]<.5f || q.glass[0]>.5f)return;
    q.glass[1]=p.scale[0];q.glass[2]=p.scale[1];q.glass[3]=p.offset[0];
    q.scene[3]=p.offset[1];q.wet[3]=2.f;
}
// Explicit unzoomed horizontal FOV, never learned from a possibly aimed first
// frame. Uniform projection about the optical centre commutes with layer roll.
// Wider-than-reference views keep the resting frame: no unauthored outer edges.
inline float ApplyCameraFovProjection(const MaterialProjection& p,float referenceHorizontalFov,
    float aspect,float (&rect)[4]) noexcept {
    if(!p.valid || !std::isfinite(referenceHorizontalFov) || referenceHorizontalFov<20.f || referenceHorizontalFov>160.f ||
       !std::isfinite(aspect) || aspect<=0)return 1.f;
    for(float v:p.scale)if(!std::isfinite(v) || v<.1f || v>16.f)return 1.f;
    for(float v:p.offset)if(!std::isfinite(v) || std::abs(v)>.5f)return 1.f;
    for(float v:rect)if(!std::isfinite(v))return 1.f;
    if(std::abs(p.scale[1]/(p.scale[0]*aspect)-1.f)>.01f)return 1.f;
    const float referenceScale=1.f/std::tan(referenceHorizontalFov*3.14159265358979323846f/360.f);
    float scale=p.scale[0]/referenceScale;
    if(!std::isfinite(scale) || scale<=1.0001f)return 1.f; // exact rest/widened identity
    scale=std::min(scale,16.f);
    rect[0]=p.offset[0]+(rect[0]-p.offset[0])*scale;
    rect[1]=-p.offset[1]+(rect[1]+p.offset[1])*scale; // rect Y is down
    rect[2]*=scale;rect[3]*=scale;
    return scale;
}
inline void ConfigureMaterialScene(ShaderQuadConstants& q,const MaterialProjection& p,
    unsigned width,unsigned height,bool linear) noexcept {
    if(!p.valid || !width || !height || q.surface[0]<.5f || q.glass[0]>.5f)return;
    q.glass[1]=p.scale[0];q.glass[2]=p.scale[1];q.glass[3]=p.offset[0];
    q.scene[0]=1.f/width;q.scene[1]=1.f/height;
    q.scene[2]=linear?1.f:2.f;q.scene[3]=p.offset[1];
}
} // namespace ovl

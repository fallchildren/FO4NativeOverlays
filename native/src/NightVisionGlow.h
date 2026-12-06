#pragma once
#include "ShaderConstants.h"
#include <array>
#include <cmath>

namespace ovl {
// Artistic, near-eye emission, not scene bloom or a reconstructed 3D cavity.
// Zero strength is the default: no owner field or extra source draws.
struct NightVisionGlow {
    float strength{}, radius{.35f}, specular{.03f};
    std::array<std::array<float,2>,2> sourceCenters{{{.35f,.5f},{.65f,.5f}}};
};
// Optical halation is separate from material illumination. Absent = disabled.
// Radius is measured in viewport-height fractions, not texture pixels.
struct NightVisionHalation {
    float strength{}, radius{.018f}, threshold{.2f}, knee{.06f};
};
// PS b3, independent of both Quad and the world-grading buffer. Missing/zero
// means no extra illumination. Source positions follow the glass quad exactly.
struct ShaderNightVisionGlowConstants {
    float control[4]{}; // enabled, strength, screen-height radius, specular fraction
    float emitters[2][4]{}; // screen UV XY, virtual depth, reserved
    float frame[4]{}; // extraction inverse size XY, viewport aspect, source activation
};
static_assert(sizeof(ShaderNightVisionGlowConstants)==64);
inline std::array<float,2> GlowSourceScreenUV(const ShaderQuadConstants& q,
    const std::array<float,2>& uv) {
    const float cx=q.rect[0]+q.rect[2]*.5f, cy=-(q.rect[1]+q.rect[3]*.5f);
    const float aspect=q.transform[1]>0.f?q.transform[1]:1.f;
    float x=(q.rect[0]+uv[0]*q.rect[2]-cx)*aspect;
    const float y=-(q.rect[1]+uv[1]*q.rect[3])-cy;
    const float sn=std::sin(q.transform[0]),cs=std::cos(q.transform[0]);
    const float rx=(cs*x-sn*y)/aspect,ry=sn*x+cs*y;
    return {(cx+rx)*.5f+.5f,.5f-(cy+ry)*.5f};
}
} // namespace ovl

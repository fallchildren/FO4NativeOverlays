#pragma once
#include <cstddef>

namespace ovl {
// Shared by renderer and offscreen shader tests. Matches HLSL Quad exactly.
struct ShaderQuadConstants {
  float rect[4];
  float uvScale[2], uvOffset[2];
  float tint[4], params[4], transform[4], scriptParams[4], timing[4];
  float surface[4], breathing[4];
  float keyDirection[4], fillDirection[4];
  float keyColor[4], fillColor[4], interiorAmbient[4];
  float glass[4], scene[4], wet[4];
  float sceneVisibility[4]; // x=0 disabled or 1+minimumCoverage; encoding (0 absent/1 sRGB/2 linear), inverse extent
};
static_assert(sizeof(ShaderQuadConstants) == 288);

// PS b2. Absent/zeroed means "no night-vision grading", so an unbound buffer is
// a no-op and the accepted composite path stays bit-identical.
struct ShaderNightVisionConstants {
  float tint[4];     // rgb = evaluated NV tint, a = evaluated tint strength
  float grading[4];  // x brightness, y contrast, z saturation, w world-only reference selector
  float add[4];      // reserved, zero; parameter adds are folded into grading
  float control[4];  // x enabled, y pass mode (0 artwork / 1 world), z age, w A/B mode
};
static_assert(sizeof(ShaderNightVisionConstants) == 64);
static_assert(offsetof(ShaderQuadConstants, glass) == 224);
static_assert(offsetof(ShaderQuadConstants, scene) == 240);
static_assert(offsetof(ShaderQuadConstants, wet) == 256);
} // namespace ovl

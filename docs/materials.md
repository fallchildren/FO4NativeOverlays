# Materials and lighting

## Texture channels

A normal-lit layer accepts colour, normal and material DDS maps. Colour uses its
DDS colour encoding. Normal maps contain linear XY (+X right, +Y up); positive Z
is reconstructed. BC5_UNORM is recommended; `normalStrength` is clamped to0..4.

Material ABI3 uses:

| Channel | Meaning |
| --- | --- |
| R | Specular strength |
| G | Smoothness |
| B | Environment reflection mask |
| A | Ambient visibility, not opacity |

Maps are linear, not sRGB. RG formats default environment masking to0 and ambient
visibility to1. The scalar `roughness` setting supplies the no-map fallback;
texture G itself is smoothness. Alpha coverage comes from the colour texture.

**Migration:** material maps authored for roughness/metallic interpretation must
be converted before use with2.x. Merely changing the dependency version does not
convert their channels. Papyrus API function declarations remain unchanged.

## Lighting

The direct response uses independent specular strength and smoothness with white
specular tint and unit multipliers. Diffuse response remains independent of the
environment mask. This is a material renderer using engine lighting inputs, not
a native world-mesh rendering pass or a complete BGSM loader.

The renderer combines authored lighting, eligible engine sun/local lights and
ambient inputs. At most four eligible local lights are retained. On the verified
1.11.240 runtime, room-scoped unshadowed point and box lights can qualify via an
explicit match to the current main-camera room. Boxes also require the eye to
be inside their oriented volume. Both use the same direct material response and
source specular flag; box attenuation is sampled at the eye and applied once.
Unknown room context excludes room-scoped lights rather than admitting every
room visible through a portal. Full world/helmet occlusion is not reconstructed.
Camera and per-layer view rays affect response; see [projection](view-projection.md).

On verified Fallout 4 1.11.240 outdoor frames, the direct sun also uses the
stock near shadow cascade. Three GPU samples span a small area near the eye
(center, left, right). They are taken during the sun draw, before that depth
target can change, and consumed only by the matching scene, camera, light and
frame. The overlay smoothly blends the samples in camera space so one side can
brighten before the other, without swapping artwork or projecting a sharp world
edge onto individual pixels. Only direct sunlight (diffuse and specular) is
attenuated. Ambient, local lights, glass and the game's own shadows are unchanged.
If either side is outside the covered map area, the entire visor uses the center
sample. Missing or ambiguous center samples and unsupported layouts keep the
previous sun response. No shadow state is carried across frames or scenes.

A small angular spread softens the visor’s authored self-shadow edges from
engine local lights. Height-field visibility affects direct lighting only; see
[height shadows](height-shadows.md). Glass retains its separate optical path.

## NV interior glow prototype

An optional post-2.0.0 extension adds diffuse-dominant illumination driven by the
NV image to selected structural layers. It uses existing material channels and
normals; it is not artwork grading or a replacement for the authored cubemap.
See [NV interior glow](night-vision-glow.md) for opt-in settings and limits.

## Environment reflections

An optional `Data/F4SE/Plugins/NativeOverlays/steel-environment.dds` supplies the
shared world-space reflection environment. It must be a linear RGBA16F64x64
cubemap with six faces and seven mip levels. It is an authored environment, not
a live room capture. Invalid supplied resources fail preparation; missing
resources use the available fallback path.

Reflection response is modulated by specular strength, smoothness, environment
mask and ambient visibility. A faint cubemap contribution and low diffuse fill
provide artistic dark readability, fading as real lighting increases. They are
not measured illumination and should not be used to diagnose light direction.

## Boundaries

Material ABI3 does not change the Papyrus API or constant-buffer sizes. It does
change material-channel semantics. Do not mix a2.x shader with1.x material maps.
Required resources are prepared and committed atomically. Pipeline retries occur
when relevant inputs change, rather than repeatedly compiling a failed source.

The optional developer material controls are documented in
[material diagnostics](material-diagnostics.md).
Ordinary dirt/scratch artwork can separately opt into the experimental
[scene-visibility response](scene-visibility.md); normal-lit materials cannot.

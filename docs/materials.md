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
ambient inputs. At most four eligible local lights are retained. Captured local
light attenuation is approximate for near-eye layers, and full world/helmet
occlusion is not reconstructed. Camera and per-layer view rays affect response;
see [projection](view-projection.md).

Height-field visibility affects direct lighting only; see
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

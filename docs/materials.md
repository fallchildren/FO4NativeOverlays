# Materials and lighting

## Texture channels

Use separate colour, normal and material maps on an ordinary layer:

```json
{
  "texture": "interior.dds",
  "normalMap": "interior-normal.dds",
  "materialMap": "interior-material.dds",
  "normalStrength": 1.0,
  "roughness": 0.7,
  "lighting": true
}
```

- **Colour:** RGB/alpha artwork; use the DDS format/view's intended colour encoding.
- **Normal:** linear XY, +X right and +Y up; positive Z is reconstructed.
  BC5_UNORM is recommended. `normalStrength` clamps to 0..4.
- **Material R:** linear roughness, clamped to .04..1. Without a map, the scalar
  `roughness` is used (default .7).
- **Material G:** linear specular weight in recognized multi-channel formats;
  BC5_UNORM is recommended. Single-channel maps use specular weight 1. B/A are
  ignored. This is not metallic/roughness/AO packing.

Normal/material maps must not use sRGB views. A nonempty material map requires a
normal map. Declared maps are required resources: missing/invalid files do not
silently substitute defaults while reporting ready. See [resources](resources.md).

## Lighting

`normalMap` enables the directional material path. `lighting: true` allows
lighting/environment processing. Keep emissive/readout layers unlit unless that
processing is intended. Lighting changes RGB, not coverage: an opaque surface
remains opaque in darkness.

The root `interiorLighting` object configures a two-light authored rig:

```json
"interiorLighting": {
  "ambient": [0.24, 0.24, 0.24],
  "lights": [
    { "direction": [-0.75, 0.5, 1.0], "color": [0.85, 0.74, 0.59] },
    { "direction": [0.8, -0.1, 1.0], "color": [0.12, 0.17, 0.23] }
  ]
}
```

These are the default values. If present, `lights` must contain exactly two
objects: key slot 0 and fill slot 1. Directions are finite/nonzero and normalized;
axes are +X right, +Y up, +Z toward the viewer. RGB values are linear, clamped to
0..4. This is a directional material model, not full metallic PBR/self-shadowing.

After the [dependency guard](integration.md), scripts can set per-instance key/
fill colours and ambient using `SetInstanceLightColor` and
`SetInstanceInteriorAmbient`. Changes smooth natively; do not animate them every
frame in Papyrus. Explicit key overrides take priority over automatic engine
lighting. Overrides survive reload; recreate to restore definition defaults.

The global `engineLighting` [setting](settings.md) permits bounded ambient/sun/
local-light capture. Invalid/unavailable data falls back to authored lighting.
An instance's explicit `SetInstanceAutoLighting(..., false)` also withdraws its
engine-lighting permission. Powered local light and ambient remain distinct.

## Actor gain

`environmentLighting` is a separate, optional actor-light-to-ambient scalar. It is
not engine colour capture or exposure reconstruction. It is off by default.

```json
"environmentLighting": {
  "enabled": false,
  "source": "actor",
  "rawDark": 0,
  "rawBright": 1000,
  "minGain": 0.15,
  "maxGain": 1.0,
  "fallbackGain": 1.0,
  "adaptation": 0.8
}
```

**The endpoints above are illustrative, not a calibrated engine range.** Choose
and test your own mapping. Only `actor` is supported. Enabling requires explicit
finite `0 <= rawDark < rawBright`; a disabled calibrated profile can later be
permitted through `SetInstanceAutoLighting`. Gains clamp to 0..4, max must be at
least min; adaptation clamps to .05..10 seconds. Mapping is linear/clamped between
endpoints, smoothed per instance, with fallback for stale/unavailable samples.

On normal-lit layers it affects ambient, not powered local light/highlights.
It does not alter alpha or infer an RGB hue. Disabling restores a neutral scalar.
Do not treat the actor's light estimate as photometrically calibrated illumination.

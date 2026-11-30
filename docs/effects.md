# Glass, rain and breathing condensation

Capabilities are declared on layers; Papyrus supplies gameplay permission. Native
code handles animation/weather/movement sampling. There is no per-frame effect
update API or general arbitrary effect stack.

## Glass

The first layer may be a single unlit, normal-blend glass aperture:

```json
{
  "texture": "lens-mask.dds",
  "anchor": "cover",
  "motionGroup": "glass",
  "depth": 0.6,
  "scriptTint": true,
  "glass": {
    "tintStrength": 0.22,
    "rainStrength": 1.0,
    "refractionPixels": 3.0,
    "dropletsMap": "../glass-fx/toadstorm-droplets.dds",
    "rivuletsMap": "../glass-fx/toadstorm-rivulets.dds"
  }
}
```

The example map paths assume your JSON is directly under
`Data/NativeOverlays/<YourMod>/`. Adjust them if you use deeper directories.
The framework supplies both shared rain DDS maps; your mod supplies its lens mask.

- Mask coverage clips the optical effect. Foreground artwork is separate and
  should be ordered after the glass.
- `tintStrength` defaults .22 and `rainStrength` 1; both clamp to 0..1.
  `refractionPixels` defaults 3, clamped to 0..8 pixels.
- `scriptTint` uses instance parameter slots 0..2 as transmission RGB, rather
  than painting a flat colour over the scene. Physical tint/refraction is distinct
  from automatic [night vision](night-vision.md).
- Supply both rain maps or neither; they are linear data, not colour maps. A
  glass layer cannot also declare ordinary normal/material maps.
- If scene capture or optical inputs are unavailable, dry multiplicative tint is
  retained rather than replacing the world with an invalid sample.

Keep the lens, attached dirt/damage and condensation on the same source canvas,
anchor, motion group and depth so they move together. Draw opaque framing above
those layers. Glass does not turn the world into a small moving aperture for NV.

## Rain

New instances have rain permission **off**. After the [version guard](integration.md):

```papyrus
NativeOverlays.SetInstanceRainEnabled(owner, handle, true)
NativeOverlays.SetInstanceRainExposure(owner, handle, 1.0)
```

Native weather and coarse shelter sampling govern accumulation. `rainExposure`
is an additional script shelter factor, clamped to 0..1, not a rain-on switch.
The API spelling is `SetInstanceRainExposure`; it is not a JSON property.
Disabling rain stops production and lets the surface dry. Droplet/rivulet visual
production stops during drying; water does not disappear instantly.

Shared maps and their animation are provided by the framework. Your mod does not
need to copy the shader or bundle duplicate rain resources. A JSON `effects`
string such as `rain_droplets` does not enable this capability.

The shared maps are 2048×2048 **RGBA8_UNORM**, with 12 mip levels. They preserve
all top-level source PNG texels without BC3 block-compression error; this is an
encoding improvement, not extra source resolution/detail. All four channels are
packed data, filtered independently with linear BOX averages in a float working
chain—no sRGB conversion, alpha premultiplication or normal renormalization.
The pair uses about **42.67 MiB**, versus 10.67 MiB for the former BC3 pair (about
32 MiB more format/mip payload, not a measured driver-VRAM figure). Rain tiling,
scale, animation and weather/shelter policy are unchanged.

Source authoring only: install NumPy and Pillow, then run
`python3 scripts/generate_rain_maps.py` from the repository root. Add `--check`
to verify exact reproduction without writing files. Normal builds package the
committed DDS files and do not need these Python modules. Upstream sources,
LGPL-2.1 attribution and conversion details remain under
`third_party/toadstorm-rainyglass/`.

## Condensation

Use one dedicated carrier layer, not a breath capability on every surface:

```json
{
  "texture": "condensation.dds",
  "anchor": "cover",
  "motionGroup": "glass",
  "depth": 0.6,
  "breath": { "enabled": true, "maxOpacity": 0.12 }
}
```

Your mod supplies the condensation texture/coverage. `enabled` defaults true
inside the object; absent `breath` means no eligibility. `maxOpacity` defaults
.12 and clamps to 0..0.3. Permission also defaults off:

```papyrus
NativeOverlays.SetInstanceBreathEnabled(owner, handle, true)
```

Movement/exertion drives a native exhale/film response and recovery. Disabling
stops new production while film dissipates. Missing/stale samples suppress
production; hidden/menu/load resets can clear transient film. Permission is
session-local and must be reapplied after recreation. Motion intensity zero does
not disable breathing.

This is textured condensation haze, not smoke or scene blur. Author coverage to
keep the aim region clear, and avoid tinting the carrier unless intentional.

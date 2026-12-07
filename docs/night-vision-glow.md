# NV-driven interior glow (development prototype)

This is a working-tree extension after the 2.0.0 release, not functionality
provided by the published 2.0.0 DLL. Use a matching DLL, shader and definition.
It is **illumination from an approximate near-eye emitter**, not screen bloom,
full-artwork NV grading or physical bounced light from a reconstructed helmet.
No Papyrus/API change or material-channel conversion is required.

## Opt in on structural material layers

The definition must start with its existing glass aperture. Add the following
only to normal-blend layers with `lighting`, `normalMap` and `materialMap`:

```json
"nightVisionGlow": {
  "strength": 1.1,
  "radius": 0.5,
  "specular": 0.02,
  "sourceCenters": [[0.35, 0.5], [0.65, 0.5]]
}
```

| Field | Default within object | Accepted values |
| --- | --- | --- |
| `strength` | .75 | 0..4; zero disables source work when no other receiver requests it |
| `radius` | .35 | .02..1, in fractions of viewport height; broad spatial falloff |
| `specular` | .03 | 0...15, fraction of the existing direct specular response |
| `sourceCenters` | as above | Exactly two finite UV pairs in 0..1, relative to the glass quad |

Omitting the object disables it. Invalid configurations reject the definition.
Glass, breath and additive artwork cannot be receivers. It is not automatically
applied to dirt, condensation, cracks or every layer owned by another mod.

## Where the light comes from

After Fallout grades the world, but **before drawing helmet artwork**, the
renderer copies the active RGBA8 scene and decodes it once to linear light.
It samples through the owner's glass geometry and aperture alpha. Linear
emission is gently intensity-compressed; structural normal-layer coverage
removes world pixels hidden behind that owner's artwork.

A small 128x64 RGBA16F mipmapped field reduces this masked energy to two broad
left/right regional measurements. Its representative emitter positions follow
the glass motion, roll, overscan and FOV geometry. Coverage affects emitted
energy; this is not a calibrated measurement of a real tube's output power.

Only opted-in material layers receive the additional diffuse-dominant light.
Existing normals, specular strength/smoothness and local height visibility are
used. Both regions share one approximate central visibility ray; keeping its
derivatives outside the compact light loop avoids excessive release-compiler
expansion. This is not a finite-area shadow solution. NV emission does not pass through the approximate *world-light entry*
gate: it is modeled as already inside the helmet. Material channels, authored
reflection cubemap and alpha coverage are unchanged.

If the stock output path cannot be validated, the visor keeps its ordinary draw
point. If capture or extraction fails, the frame draws without NV glow; it
never reuses a previous frame's source. No engine NV contribution is suppressed.

## Historical optical-halation study (not active in stock NV)

A separate optional object belongs on the glass aperture, not the structural
material receivers:

```json
"nightVisionHalation": {
  "strength": 0.25,
  "radius": 0.018,
  "threshold": 0.2,
  "knee": 0.06
}
```

Defaults within the object are shown above; omission disables the effect.
Accepted ranges are strength 0..2, radius .002...06 of viewport height, threshold
0..1 and knee .001...5. Zero strength disables the composite. Unknown fields and
use on non-glass layers reject the definition.

The revised optical pass uses an independent owner-local **512x256 RGBA16F**
bright field (one mip, 1 MiB). Each world sample is graded with the selected NV
profile and bright-extracted **before** the four samples are averaged. It does
not reuse or intensity-compress the material-illumination field. The optical
cutoff uses peak RGB-channel signal, not Rec.709 luminance: a red or blue NV
phosphor is no longer suppressed solely by its lower photopic weight. RGB hue is
preserved. This is a stylized signal threshold, not calibrated radiometry. Structural
coverage masks this optical source, then the compositor filters it without a
second threshold and adds a restrained halo after the owner's artwork, before
HUD. This deliberately permits light to cross the opaque inner rim: the source
is aperture/structural masked, the final halo is not clipped back to the opening.
It preserves target alpha and does not blur the original scene, scratches,
material detail or HUD. It does not change the approved material illumination
strength or NV grading/eye-adaptation coefficients. Halation is disabled in
material diagnostic views, source-only/off isolation and unsupported non-linear
targets, or if its optional shader cannot be prepared.

This is a nine-tap prototype, not a full-resolution lens model. A GPU regression
checks a tiny highlight that the old threshold-after-average path erased. Four
scene samples still do not guarantee capturing every subpixel highlight, and
filter stability may need refinement after visual review. Bounded `NV optical
halo` logs report source readiness, skips and actual composite submission; they
do not measure the field's energy. The extra fullscreen samples
have not been certified for in-game frame time. Changing radius/threshold and
strength is independent of the structural illumination settings.

## Safety, cost and limits

The field is owner-local, GPU-only and approximately 85.3 KiB including all mips,
counted in the existing resident-resource budget. Source extraction and structural
mask draws add work; two material-light evaluations and one shared local height
trace are additional pixel cost. Actual game performance still needs measurement.
Neither normal field path performs CPU readback or synchronous compilation.
The separately documented, explicit one-shot material diagnostic can read its
small regional field; optical rendering does not.

NV-off, missing/stale evaluated source, failed world submission, disabled NV
replacement, unavailable capture or field failure disables the extra term. Source
fields are invalidated each frame; hiding/resetting/replacing an owner cannot
reuse an old valid frame. Allocation failures are backoff-limited. Device reset
releases fields; budget pressure can evict them without breaking normal NV or
artwork. Pipeline save/restore covers the extra PS b3 and t5 slots. Existing Quad
272-byte Quad prefix and NV 64-byte layout remain unchanged; scene visibility
appends 16 bytes to Quad, while glow uses its own 64-byte CB.

The material-illumination path has **no temporal history**. Optional optical
halation is the separate spatial filter described above. Both use coarse scene samples; very small moving highlights may need improved
filtering. Emitters are artistic proxies, not actual eyepiece geometry. Local
height visibility is not full cavity/cross-layer occlusion, area-light transport
or multiple-bounce GI. The low specular fraction avoids dominating the result;
true finite-area highlights are not implemented.

## Controlled NV comparison

The working-tree repair adds an owner-scoped `nvGlow` switch to the existing
hot-reloaded `material-debug.json`. It is independent of `enabled`: leave material
diagnostic shading disabled for the comparison.

```json
{
  "schemaVersion": 1,
  "enabled": false,
  "owner": "fcNCR.HelmetVisor",
  "nvGlow": "off"
}
```

Compare the same NV view with `off` (no extraction or receiver term),
`source-only` (extract/mask/reduce, do not light the material) and `on` (both).
Missing `nvGlow` retains definition opt-ins. The source-only image must match
off before tuning illumination. Mode changes log evaluated NV parameters and
receiver field/b3/t5 binding status; they do not read pixels back. Extraction now
uses scoped pipeline-state preservation rather than partial manual rebinding.
These controls never change Fallout's stock world grading.

`ACCEPT_MS_LICENSE=1 make check-nv-glow` runs focused synthetic GPU checks for
source tint/brightness, masking, normal response, zero/off behavior, coverage,
resource limits and state restoration. It also renders NV around masked
extraction and requires unchanged pixels plus bit-identical redraw without
rebinding. These are not live-game visual approval or FPS measurements.

An optional `--nv-glow-assets <NativeOverlays-assets-root>` argument to the
shader-check executable repeats the probe using consumer lens/albedo/normal/
material DDS files and both structural masks. Its scene remains synthetic and
the material view direct-only. Consumer assets are not required by the framework
suite and are not bundled. Logs report field allocation/failure without per-frame
readback.

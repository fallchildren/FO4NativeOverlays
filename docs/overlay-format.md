# Overlay definition format

One JSON file per overlay, anywhere under `Data/NativeOverlays/`. Files are
plain JSON with optional `//` line comments. Trailing commas are **not** allowed.

This is the **schema-1 contract for NativeOverlays 2.0.0**. See the [public API/compatibility contract](api.md).
Unknown top-level keys are ignored, but are not evidence that newer semantics
are supported. Optional `"schemaVersion": 1` declares the supported schema;
omission also means 1. Explicit unknown versions and malformed version types are
rejected, not silently interpreted as older definitions.

The reader bounds input to 1 MiB, nesting to 64 values deep, total JSON
values to 65,536, layers to 32, and motion groups to 16. Numeric motion/layer
properties must have finite numeric types (not booleans or float overflow).
Duplicate keys, malformed numbers, raw string controls and invalid unicode
escapes/surrogates are rejected. Unicode escapes decode to UTF-8; this alone is
not a certification of every Windows Unicode filesystem path. Texture/map paths
are bounded to 1024 bytes without controls; names to 256, group names to 128.
Reserved `hideIn`/`effects` arrays hold at most 64 strings of 128 bytes each;
`match` strings are bounded to 1024. File paths passed to loading are bounded to
4096 bytes without controls. Readers use best-effort size/timestamp change checks;
same-size writes with deliberately preserved timestamps cannot be detected.

A malformed definition is rejected as a whole, never partially installed by
skipping individual bad layers. On replacement, old ready resources survive.
Syntax errors include a line; schema/property errors identify the failing field.

## Example

```json
{
  "name": "examplemod-visor",
  "layers": [
    { "texture": "lens-mask.dds", "anchor": "cover", "depth": 0.6, "scriptTint": true,
      "glass": { "tintStrength": 0.22, "rainStrength": 1.0, "refractionPixels": 3.0 } },
    { "texture": "glass_dirt.dds", "anchor": "cover", "depth": 0.6, "opacity": 0.45 },
    { "texture": "visor_frame.dds", "anchor": "cover", "depth": 0.4 }
  ],
  "motion": { "turnLag": 0.14, "gain": 0.006, "maxOffset": 0.018, "locomotionGain": 0.004 }
}
```

## `name`

Optional string. Used in logs/diagnostics. Defaults to the file name.

## `match`

Legacy/reserved metadata, **not an active native equipment resolver**. Papyrus
selects the definition and owns equipment policy; the renderer does not enforce
these fields. The historical field spellings remain parseable:

| Field | Meaning |
|---|---|
| `keyword` | Reserved keyword hint; not resolved by native rendering. |
| `form` | Reserved plugin/form hint; not resolved by native rendering. |
| `modelPath` | Historical model-path hint; no legacy-framework adapter is implemented. |

## `when`

| Field | Default | Meaning |
|---|---|---|
| `firstPerson` | `true` | Show when the camera is in first person. |
| `thirdPerson` | `false` | Show in third person. Normally you do not want this. |
| `hideIn` | `[]` | Menu names that hide the overlay while open, e.g. `"pipboy"`, `"dialogue"`, `"terminal"`, `"console"`. |

These fields also remain metadata, not enforced native visibility policy.
Papyrus owns menu/camera visibility and changes instance state without reloading
its resources. See [instances](instances.md) and the [integration guide](integration.md).

## `layers`

Required, at least one (maximum 32). Drawn in array
order, first entry at the back.

| Field | Default | Meaning |
|---|---|---|
| `texture` | — | Required. File name, relative to the definition. `.dds` is the expected format. |
| `normalMap` | none | Optional relative DDS path. Linear XY normals, +X right/+Y up; positive Z reconstructed. BC5_UNORM recommended. Enables the initial fixed interior lighting rig. See [materials](materials.md). |
| `normalStrength` | `1.0` | Normal XY strength, clamped to `0..4`; finite values only. |
| `glass` | none | Optical aperture compositor; first/unique, unlit normal-blend layer. Tint/rain strengths 0..1, refraction 0..8 pixels. Optional `dropletsMap`/`rivuletsMap` linear data maps are supplied together in dedicated glass slots. Needs matching DLL/shader/API. See [glass and rain](effects.md). |
| `breath` | none | Optional condensation capability object: `enabled` (default true within object), `maxOpacity` (default .12, clamp 0..0.3). Requires per-instance Papyrus permission. Use once on a dedicated glass-attached carrier; see [condensation](effects.md#condensation). |
| `roughness` | `0.7` | Scalar no-map fallback highlight parameter, clamped to `.04..1`; finite values only. A material map supplies smoothness in G. |
| `materialMap` | none | Optional relative linear DDS path; ABI3 channels are R specular strength, G smoothness, B environment mask, A ambient visibility (not opacity). RG/BC5 default mask0, visibility1; R/BC4 also defaults strength1. Requires `normalMap`. See [materials](materials.md). |
| `anchor` | `"fill"` | Placement, see below. |
| `depth` | `1.0` | Parallax scale, `0.0`–`4.0`. Higher moves more under inertia. |
| `blend` | `"normal"` | `"normal"` (alpha) or `"additive"` (glows, readouts). |
| `opacity` | `1.0` | Per-layer multiplier, `0.0`–`1.0`, multiplied by the owned instance's opacity. |
| `lighting` | `false` | Opt into lighting/environmental processing; normal-lit layers can receive engine lighting when settings/permissions allow. Unlit layers bypass it. See [lighting](materials.md#lighting). |
| `opacityTimeline` | absent | Per-layer opacity keyframes. See [timelines.md](timelines.md). |
| `motionGroup` | empty | Named native motion profile; empty uses root `motion`. |
| `scriptTint` | `false` | Ordinary layers multiply texture RGB by Papyrus RGB parameters; a `glass` aperture instead uses that colour as transmission hue. Alpha is independent. |
| `oversized` | `true` | Pad the quad by the maximum motion offset so a shifting layer never exposes an edge. Turn off only for corner-pinned elements. |

### Anchors

| Value | Behaviour |
|---|---|
| `fill` | Stretch to the whole screen. Ignores aspect ratio. |
| `fit` | Preserve aspect ratio, letterboxed inside the screen. |
| `cover` | Preserve aspect ratio, centre and crop to cover the screen. Motion overscan uniformly scales both dimensions. Opt-in; default remains `fill`. |
| `bottom-left`, `bottom-right`, `top-left`, `top-right` | Pin to that corner at the texture's own size. |
| `center` | Centre at the texture's own size. |

There is deliberately no fixed canvas size. `fill` supports arbitrary viewport
sizes but distorts proportions when the viewport and artwork aspects differ.
`cover` avoids distortion and letterboxing by cropping; at extreme aspects this
can crop away the brow/nose or side structure. It does not replace aspect-specific
art variants. Use the same source canvas size and anchor for glass-attached
layers to preserve alignment. Corner anchors retain native texture-pixel sizing.

## `environmentLighting`

Optional root-level automatic environmental gain, off by default. Only the
experimental `source: "actor"` is supported. An enabled profile must explicitly
provide finite `0 <= rawDark < rawBright`; it cannot silently invent calibration.
`minGain` (default .15), `maxGain` (1) and `fallbackGain` (1) clamp to 0..4;
maxGain must be >= minGain. `adaptation` (.8 seconds) clamps to .05..10.
A finite nonnegative raw actor-light reading maps linearly between the endpoints,
clamped to the gain range, and is smoothed per instance. Unavailable data targets
fallback. Shared manual RGB still multiplies this scalar; normal-lit surfaces
apply it only to ambient, not powered local lights. No alpha or automatic RGB hue
changes. Hidden/unready instances freeze auto gain; disabling restores neutral.
See [actor gain](materials.md#actor-gain) for calibration and fallback limits.
This actor-driven ambient scalar is distinct from the accepted v3 engine
ambient/sun/local-light capture selected by [runtime settings](settings.md).

## `interiorLighting`

Optional root-level normal-lit rig: `ambient` is a finite linear RGB triple;
`lights`, if present, contains exactly two objects (key/fill) with `direction`
and `color` triples. Nonzero directions are normalized; colours clamp to 0..4.
Defaults preserve the warm-key/cool-fill rig. Owned-instance Papyrus colour and
ambient targets are smoothed natively. These are local directional lights, not
automatic world-light sampling; see [lighting](materials.md#lighting).

## `motion`

All optional.

| Field | Default | Meaning |
|---|---|---|
| `turnLag` | `0.04` | Spring smooth time in seconds, clamped 0–2. Zero snaps to the motion target; it does not disable motion. |
| `accelerationGain` | `0.0` | Additional smoothed acceleration/braking response, 0..1, within locomotion gain/depth/intensity. |
| `landingGain` | `0.0` | Additional bounded landing compression/settling, 0..1, within locomotion gain/depth/intensity. |
| `gain` | `0.004` | Translation in screen fractions per radian/second, clamped 0–0.1. |
| `maxOffset` | `0.015` | Maximum translation in screen fractions before depth scaling, clamped 0–0.05. |
| `locomotionGain` | `0` | Opt-in velocity-driven gait/strafe gain, clamped 0–0.02. Inputs/calibration pending runtime validation; see [motion](motion.md). |
| `rollGain` | `0` | Turn-rate-to-roll gain, clamped 0–0.1. Zero disables roll. |
| `maxRoll` | `0.01` | Maximum roll in radians before depth scaling, clamped 0–0.05. |
| `sprintBob` | `0.3` | Reserved; parsed but not driven yet. |
| `hitKick` | `0.5` | Reserved; parsed but not driven yet. |
| `fireKick` | `0.4` | Reserved; parsed but not driven yet. |

Native code samples camera rotation per draw and advances translation and roll
springs. Layers using the same motion group share that spring response; equal depths keep
attached surfaces aligned.
Layers with `oversized: false` stay fixed. Oversized layers receive geometric
padding for bounded translation and roll; it slightly crops their artwork.

`NativeOverlays.SetMotionIntensity(0..1)` scales translation and roll. Zero clears
motion and keeps static overlays visible. There is no MCM integration yet.
`ResetMotion()` clears camera history after a scripted teleport. Camera-state
changes, game loads, menus, large angular snaps and frame gaps also reset motion.
Camera axes and movement direction still require in-game validation. FOV-based
gain normalization and low-pass input filtering remain future work.

### Near-eye FOV projection

Ordinary definitions stay screen locked. An optional root object
`"projection": {"referenceHorizontalFov": 80}` projects the entire stack during
camera zoom. The required, explicit unzoomed horizontal reference is within
20..160 degrees; it is not learned from a possibly aimed first frame. At that
reference the resting rectangles are unchanged. Helmet/glass/grime/breath layers
crop together without fading or changing the game HUD. Unsupported/widened
projection remains neutral. See [camera projection and limits](view-projection.md).

### Named motion groups

`motionGroups` is an optional root object with up to 16 named profiles. Each
profile inherits fields from root `motion`, then overrides its own fields. A
layer selects one with `"motionGroup": "glass"`; an absent/empty name uses root
motion. Unknown group references are rejected. Group names are case-sensitive.

```json
{
  "motion": { "turnLag": 0.12, "gain": 0.004, "maxOffset": 0.015 },
  "motionGroups": {
    "glass": { "gain": 0.006 },
    "rim": { "gain": 0.002, "rollGain": 0.003 }
  },
  "layers": [
    { "texture": "lens.dds", "motionGroup": "glass", "depth": 0.3 },
    { "texture": "grime.dds", "motionGroup": "glass", "depth": 0.3 },
    { "texture": "rim.dds", "motionGroup": "rim", "depth": 0.15 }
  ]
}
```

Groups have independent native spring state. Attached dirt/cracks should use the
same group and depth as their glass. Array order still controls occlusion; groups
do not reorder layers or imply per-pixel depth-map parallax.

## `effects`

Array of strings. Parsed and logged but **not implemented yet**; a definition
using them still loads, and the missing effect is reported once at load. Native
rain is the explicit `glass` capability plus owned-instance permission, **not**
`"effects": ["rain_droplets"]`. See [glass and rain](effects.md).

## Validation

The parser rejects, with a line number:

- invalid JSON
- a missing or empty `layers` array
- a layer with no `texture`
- an unknown `anchor` or `blend`

It clamps rather than rejects out-of-range numbers: `depth` and `opacity` are
clamped to their ranges. Rationale: a typo should not stop an overlay loading
when the intent is obvious.

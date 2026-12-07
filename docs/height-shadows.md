# Optional height-field self-shadowing

Height-field visibility is independent of parallax: texture coordinates and
geometry do not move. No external shader framework is required.
The interval-atlas-v1 encoding is also supported.

```json
"directionalVisibility": {
  "encoding": "height-atlas-v1",
  "sourceSizeMetres": [0.3470716778153075, 0.19522780447624788],
  "heightRangeMetres": 0.06,
  "traceDistanceMetres": 0.032
}
```

Requires a lit, non-glass normal/material layer. Source size is the physical width
and height of the complete UV plane (not its screen crop); values must be finite
in .001..10 metres. Height range and trace distance are explicit finite values in
.0001..1 metre. ROI is not accepted. The example scale is not universal. A perspective image treated as a flat UV plane is approximate.
Higher values mean closer to the viewer (+Z); UV +U is right, +V down. Inverse roll
matches normals. An additive height offset cancels in height differences.

## Resource and binding

DDS uses a linear DX10 RGBA8_UNORM atlas at existing material t2. Top rectangle
preserves every original material mip byte. Bottom half of mip zero contains the
source-aligned height field. RG stores UNORM16, high byte R, low byte G; shader
decode is `(R*65280 + G*255)/65535` for normalized sampled channels. This weighted
decode is linear under bilinear filtering. B=255 marks valid support, B=0 marks
unavailable/open space. Filtered B must be >=.999 to accept a sample. A is reserved
255 in this field, not material ambient visibility. Original material A retains
its existing meaning. Unsupported receivers are neutral, unsupported blockers
are skipped: neither proves absence of a real blocker.

Reserved DDS words at offsets 32..72:
`DVAT, 2, originalWidth, originalHeight, 16, 8, 0, 0, 0, 0, 0`.
Resource dimensions are originalWidth by 2*originalHeight, full mip chain, exact
payload length. CPU validation and cached-hit validation distinguish ordinary,
interval and height resources; mismatches fail required-resource preparation.
Unmarked atlases cannot bind this mode. This optional resource encoding uses
material ABI3 and does not change glass ABI3.

Shader advertises `NATIVE_OVERLAYS_HEIGHT_SHADOW_ABI 1`. Draws are withheld if the
matching marker is absent. The legacy 272-byte Quad prefix and Environment352 survive; scene visibility appends 16 bytes to Quad. params.w=11
indicates this mode; the unused W components carry source width/height, height
range and trace distance. t0..t3/b0..b2 remain; scene/glass t3 is not multiplexed.

## Algorithm / cost / limits

One receiver height read plus up to eight blocker reads PER evaluated nonzero
direct source. Distances are `traceDistance*(j+1)^2/64`, j=0..7. The light's XYZ
participates in the ray-height comparison. Fixed bias .0002 metre and smooth
transition .0004 metre provide a fixed smoothing interval. This transition is not
physical penumbra or pixel-footprint AA. No random/temporal sampling. Worst case
seven sources (key, fill, sun, four eligible locals) means up to 63 height reads,
in addition to existing normal/material/scene loads. Zero-radiance sources skip
visibility through the existing common direct-accumulation path. Native light
eligibility and the four-local cap are unchanged. Actual GPU cost depends on active sources and coverage.

Only direct radiance is reduced by the shadow trace. Ambient A, scene reflection,
albedo, alpha, optics, NV, FOV and startup lighting controls remain unchanged.

A separate optional layer property `minimumAmbient` (finite 0..0.1, default 0)
provides an artistic readability floor. It floors indirect pigment response to
`base * minimumAmbient * ambientVisibility`, including metallic surfaces. It is
not captured light, a shadow bypass or an exposure change. It deliberately allows
nonblack material output with zero illumination when enabled. Raw/source-isolated
diagnostic views do not receive the floor. The fractional part of interiorAmbient.w
carries it; the legacy integer 0/1 script-ambient override remains intact. No ABI
size or texture-slot change. The default is zero. The existing
owner diagnostic `directionalVisibilityOff` bypasses height shadows too.

A single height surface loses overlapping/hidden receivers and blockers; finite
rays can miss narrow features. The source-plane approximation does not reconstruct
receiver-position light attenuation, head/room occlusion or physical thickness.
Missing support, shadow leaks and shimmer must be reviewed in game.

An atlas with the same dimensions and format as an interval atlas has the same
logical residency. Replacement can retain old
resources while staging new ones: unchanged steady state is NOT proof that peak
reload fits. No policy caps have been raised. Existing atomic commit/retry,
worker/result bounds, cache limits and optional-reflection yielding still apply.

The authoring input is ordinary height + support; it is
packaged with material mips. A general image-to-atlas authoring utility is not
implemented yet. Do not promise that arbitrary standalone height DDS files can
already be configured as another resource slot.

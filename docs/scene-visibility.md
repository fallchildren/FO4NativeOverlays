# Experimental scene-aware artwork visibility

An ordinary normal-blend layer can opt in with `"sceneVisibility": true` or
`"sceneVisibility": {"minimumCoverage": 0.75}`. The finite coverage setting must
be in [0,1], default .25. See [glass-authoring.md](glass-authoring.md) for a worked
asset-authoring example and its current validation status.
Default is false. Glass apertures, normal-lit materials, blood and breathing
layers cannot opt in: their scene/flow contracts are independent.

This is an artistic readability response, not physical glass shading or an
ambient-illumination measurement. It addresses actor-light RGB modulation
making grime/scratches conspicuous over a dark view without reducing their
coverage. The bounded candidate replaces actor dimming for opted-in artwork only;
manual RGB gain still applies. It does NOT alter global actor-light calibration, solid helmet
lighting, colour grading, NV, or other layers.

## Rendering contract

- Only the verified pre-HUD draw point (`DrawPoint::AfterUI`) is eligible.
- At the first opted-in layer of each instance, copy the active scene extent
  using the existing bounded private scene-copy path. Dirt and cracks share
  that snapshot, so later contamination does not sample already drawn dirt.
- At each fragment, average nine linear-luminance samples at centre and offsets
  of 8 pixels. The snapshot's typed-view encoding controls sRGB decoding.
- Use coverage factor `lerp(minimumCoverage, 1, smoothstep(0.001, 0.03, luminance))`.
  This is a baseline BEFORE contrast limiting, not a hard minimum final alpha.
- Replace actor dimming with artistic scene gain `clamp(sqrt(luminance), .04, 1)`
  on opted-in artwork, retaining manual tint/gain. Do not stack scene and actor
  dimming, which made the first candidate effectively disappear.
- After colour effects, cap alpha so each layer changes each original background
  channel by at most `background * .25 + .0008` in linear light. This permits
  faint wear in near-black while limiting bright scratch or dark grime contrast.
  Use the centre snapshot pixel for the bound and average only for light/coverage.
  Compute alpha in the actual target blend space: encoded and linear outputs
  both respect linear-light bounds. Two layers can accumulate up to twice this
  budget; this is not a bound on the entire composed frame.
- Optional `shadowAttenuation` (finite [0,1], default 0) fades the already
  bounded alpha in deep shadows. The full value applies at linear centre-pixel
  luminance ≤0.0002, tapers smoothly, and is zero by 0.0009. Scaling alpha and
  premultiplied RGB together reduces the layer's contribution without changing
  its pigment or exceeding the contrast budget. It is not a cell-type check.
  The NCR test uses `0.15` for grime only; values remain candidate calibration.
- No valid snapshot: transparent contamination. No matching shader marker or
  verified draw point: skip only opted-in layers. No CPU readback, engine
  memory sampling, synchronous light queries or new per-frame allocations.
- Adds at most one copy attempt per instance/pass, under the shared four-copy
  budget and existing allocation/backoff limits. It does add scene reads for
  enabled artwork. In-game performance still needs validation.

Quad b0 appends `float4 sceneVisibility` at offset 272 (total 288). Its fields
are x=0 disabled or 1+minimumCoverage enabled, snapshot encoding (0 absent /
1 encoded / 2 linear), inverse width and inverse height. Existing field offsets
and other constant buffers do not change. Matching HLSL declares
`NATIVE_OVERLAYS_SCENE_VISIBILITY_ABI 3`. For opted-in draws with marker 3,
`params.y` carries `shadowAttenuation`; time is available as `timing.x`. Marker 2
still supports the original response, without shadow attenuation. Marker 1
remains compilable with its 288-byte layout but cannot enable the feature.
Shader-cache reflection validates 288 versus legacy 272 according to those markers.

## Validation

`make test` validates default-off, valid boolean/object opt-in, bounded numeric settings, typo rejection and incompatible
layer rejection. `make check-shaders SHADER_CHECK_ARGS=--scene-visibility-study`
compiles/reflects the real HLSL and runs asset-independent D3D offscreen checks
for structural and artwork-specialized shaders: disabled legacy output,
transparent missing snapshot, retained baseline wear in dark views, full authored
coverage where contrast permits it, and encoded/linear snapshot agreement.
White scratches, black dirt and coloured artwork are tested against seven
background levels (0..1) on both linear and encoded output targets. Every
per-channel composited delta must obey the contrast budget.

NCR runtime candidate enables this only on grime/cracks, restoring their
original 0.7/0.5 authored opacities. Keep NV off during initial same-save
comparison; validate daylight and motion as well as dark indoor/outdoor views.
Source release definition remains unchanged pending that feedback.

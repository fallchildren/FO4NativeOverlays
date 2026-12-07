# Development material-lighting diagnostics

These developer views require a matching NativeOverlays 2.x DLL and shader.
No Papyrus/PEX or preset change is required to enable them. They use normal
material ABI3 and do not change glass ABI3.

## Hot control

`Data/F4SE/Plugins/NativeOverlays/material-debug.json` is a development-only
control file. A CPU worker reads at most 4096 bytes every 250 ms. No file read or
JSON parse is added to the render thread. Updates are complete fixed-size
snapshots. Missing, malformed, oversize, unreadable or symlinked controls fail
safe to **normal shading**, rather than retaining a stale debug view. Install
DLL/shader changes with the game closed; hot-switch only this control file.

```json
{
  "schemaVersion": 1,
  "enabled": true,
  "owner": "example.mod.Visor",
  "mode": "normal",
  "source": "all",
  "exposureStops": 0,
  "flatNormals": false,
  "neutralAlbedo": false,
  "unoccluded": false,
  "neutralActorGain": false,
  "logLights": true
}
```

An enabled control requires an explicit case-sensitive owner, up to 128 bytes.
Only that owner's normal-lit, non-glass surfaces are affected. Other instances,
coverage, optics, rain/breath maps, world rendering and HUD are unchanged. Unknown
keys/types/mode names reject the control. Optional `note` is a string up to 256
bytes; it has no shader effect. `enabled: false` restores production rendering.
This diagnostic opt-in is not a new opt-in for the default material response.

| Mode | Output |
| --- | --- |
| `normal` | Current production shading; source/override controls can still isolate inputs. |
| `normals` | Screen-local XYZ after strength/roll, mapped to display RGB 0..1. |
| `roughness` | Material G smoothness (legacy control name). |
| `specular-weight` | Material R specular strength, or neutral single-channel fallback. |
| `metallic` | Material B environment mask, or zero for R/RG formats (legacy control name). |
| `visibility` | Material A ambient visibility, or one for R/RG formats. |
| `ambient` | Indirect diffuse plus indirect reflection. |
| `direct` | Direct diffuse plus direct specular. |
| `specular` | Direct specular plus indirect reflection. |
| `diffuse` | Direct diffuse plus indirect diffuse. |
| `nv-glow-source` | Prototype only: raw left/right NV emission on structural material coverage, without albedo/BRDF/falloff. |
| `nv-glow-light` | Prototype only: isolated added NV material illumination, without world lights, reflections or artistic dark fill. |

The five raw data views deliberately remain visible in darkness. They are
**display-encoded diagnostic colours**, not illumination and not a test of
self-lighting. Lit modes retain linear radiance and the current rendering target's
colour handling. The raw views ignore `exposureStops` and preserve colour alpha.

`source` is one of `all`, `engine`, `authored`, `sun`, `local-0` ... `local-3`.
`engine` includes captured ambient/sun/locals, excluding the authored rig.
`authored` includes the authored ambient/key/fill, excluding captured inputs.
In the world-lighting successor, `engine` also includes the eligible clean-scene
reflection approximation. `all` uses the production fallback policy: fresh engine
ambient is not summed with the definition's ambient. Isolated `authored` still
shows that source for comparison. Sun/single-local views have no unrelated ambient contribution. Local indices are
**retained capture slots, not stable light identities**; selection can change as
the camera moves. Logs provide opaque identities and positions for correlation.

`exposureStops` is a diagnostic-only linear scale, -8..8 stops. Use zero for the
baseline. Record nonzero exposure when comparing images; it is not an automatic
exposure reconstruction or a production lighting correction. `flatNormals`
replaces normals with (0,0,1); `neutralAlbedo` uses linear RGB .18; `unoccluded`
forces ambient visibility to one. `neutralActorGain` bypasses only the actor
scalar for affected surfaces, retaining the shared manual RGB gain. That permits
a fallback-ambient comparison without silently changing the production model.
In the world-lighting successor, fresh engine ambient/scene radiance already
bypasses the actor scalar, so this flag should not change those contributions.
The earlier diagnostic-v1 build did apply the scalar there; its archived captures
and gain ratios remain historical evidence, not this successor's behavior.

## Isolating the NV glow prototype

These two views require the matching post-2.0.0 prototype DLL/shader; they are not
supported by the published 2.0.0 release. They operate on normal-mapped material
layers of the selected owner, never the world-NV pass or viewing aperture.
Use `source: "all"`; other source selections exclude this independent emitter.
Both views preserve coverage and use diagnostic-only `exposureStops`.

First inspect extraction without lighting the material:

```json
{
  "schemaVersion": 1,
  "enabled": true,
  "owner": "fcNCR.HelmetVisor",
  "mode": "nv-glow-source",
  "source": "all",
  "exposureStops": 0,
  "nvGlow": "source-only"
}
```

This displays the two reduced regional colours on their respective screen halves
within structural coverage. Albedo, normals and distance attenuation cannot hide
the field. In this explicit view only, `source-only` binds the field for display
with **zero material-light gain**; ordinary source-only rendering remains unlit.
Missing/disabled field produces black, not a stale texture sample.

Next select `mode: "nv-glow-light"` and `nvGlow: "on"`. Everything except the
added NV light is removed from the selected material output. Start with zero
exposure; use `exposureStops: 4` to inspect a small contribution at 16x display
scale if needed. This changes neither production strength nor world NV exposure.
Structural parts that receive no light will be black in this diagnostic view.

Restore `enabled: false` to return to normal artwork, keeping the desired
`nvGlow` isolation mode. A source view that is bright while the light view is dark
locates loss after extraction; both dark means inspect extraction/validity first.
These are live diagnostic views, not automatic detection of a root cause.

### One-shot numeric NV-field sample

The newer diagnostic build also accepts `sampleNVGlow: true` (default false).
It is active only with an enabled, owner-scoped `nv-glow-source` or
`nv-glow-light` view and a usable, non-bootstrap NV source. It logs the two raw
linear RGBA values from post-mask mip 6 once per control revision/field lifetime.
Change `note` to request another sample. These values are not multiplied by
`exposureStops`, material strength, albedo or receiver falloff.

This explicit developer opt-in is the exception to the normal GPU-only field:
it queues 16 bytes of half-float pixel data into a staging resource, then polls
on later frames using `D3D11_MAP_FLAG_DO_NOT_WAIT`. There is no render-thread wait
loop or explicit flush; a two-second timeout logs failure instead. Allocation is
budgeted, and disabling the diagnostic or resetting the field releases it. Pixel
payload size is not a measurement of driver overhead. Routine rendering performs
no such readback when the flag is absent or false.

## World NV reference-tone trial

The post-2.0.0 prototype additionally accepts `nvReferenceTone` (boolean, default
false). Unlike material views, this explicitly changes the **world NV image**.
It works with `enabled: false`; that flag disables material diagnostic views,
not this independently requested tone profile. If `nvReferenceTone` is explicitly
present, it overrides the matching owner's preset `nightVisionTone`; omission or
invalid/missing control files leave the preset in charge. The approved consumer
selects `nightVisionTone: "reference"` in its shipped definition, so normal installs
need no diagnostic file. Set `nvReferenceTone: false` for a legacy-profile A/B.

```json
{
  "schemaVersion": 1,
  "enabled": false,
  "owner": "fcNCR.HelmetVisor",
  "nvReferenceTone": true
}
```

The profile is requested only while that owner has a visible, nonzero-opacity,
ready glass overlay. An empty owner applies to any such overlay. It affects only
a successful automatic replacement world pass; raw bootstrap, diagnostics that
bypass grading, and the original engine fallback are not regraded. The log's
`NV world tone` reports requested profile, pass mode and whether it was applied.

This is a static visual approximation to a softer third-person reference, **not**
an emulation of the engine HDR/exposure chain or a guaranteed screenshot match:

- Preserve the existing low-light gain and evaluated brightness/saturation.
- Reduce only contrast above 1 toward 1, by 60% at full tint activation.
- Roll highlights above .8 through a bounded shoulder before tinting.
- Apply evaluated tint in linear light rather than encoded RGB.
- Recover dim nonzero samples with a black-preserving shadow toe.
- Apply a static, hue-preserving display-luminance balance (`Y^0.35` at full
  activation, multiplied into encoded RGB) to reduce the over-lifted middle
  range. It fades to identity with activation; this is not temporal adaptation.

Eye-adaptation timing/settings, source evaluation, helmet illumination, authored
textures, material strength and HUD grading are unchanged. The illumination source
continues using legacy transfer; its output is bit-identical when this selector
alone changes in the synthetic GPU check. Neutral activation and NV-off preserve
the legacy result. NV stays 64 bytes; Quad is now 288 bytes with the scene-visibility extension; the world
copy uses a previously reserved grading component.

### Explicit optical-only visibility probe (new diagnostic build)

`nvHalationBoost: true` multiplies only optical halo strength by 16, with normal
artwork left visible. Default false restores exact production strength. Like
`nvHalation`, it is independent of `enabled`; the optional owner scopes it, and
an empty owner applies globally. It does not change world NV, eye adaptation,
material illumination, source threshold or target alpha. The halo submission log
reports `diagnosticGain`. This is a brief diagnostic comparison, not a production
tuning recommendation. Use only after installing the matching newer DLL; older
strict control parsers will reject the unknown key. Reset it to false after the
comparison.

## Bounded performance capture (new diagnostic build)

`profile: true` requests one global 30-second overlay capture, independent of
`enabled`, owner or diagnostic shading. Normal artwork remains unchanged. It logs
`perf capture` snapshots every five seconds and disables collection at the end;
keeping the flag true does not restart the same process capture. To repeat, set
false, allow at least one second of focused gameplay for the watcher/render tick,
then set true. Remove/reset the flag after use; a new game process can see a
remaining true flag as a new request. Install the matching DLL first: older strict
parsers reject unknown keys.

If the public profiling API already owns a capture, this request does not stop or
reset it. An explicit API call during diagnostic collection takes ownership. GPU
queries use DONOTFLUSH polling only; no waits or frame-flushing readbacks are added.
The report includes the previously uncounted material-scene copy, in addition to
optical copies. CPU copy windows are per-call measurements; GPU copy totals are
per sampled draw. Counters span the capture epoch; mean/p95/max describe the most
recent **256** samples, not the whole game or all elapsed time. The camera field
labels the report instant, not every sample. These are instrumented overlay
scopes, not total game FPS or proof of the whole plugin's CPU cost. GPU timestamp
intervals are not isolated shader benchmarks; CPU/GPU values overlap and must not
be added as independent frame taxes.

For comparison use separate captures of a fixed scene: first person, third
person, then first person with NV on. Keep weather, camera direction and settings
fixed; don't start during asset/shader loading or combat. Third person can have
zero visor GPU samples because no draw is submitted, not because all plugin work
is free. Do not mix views in one rolling window and subtract their averages.

## Bounded lighting audit

With the control enabled and `logLights: true`, engine/material audits run at
most once per second even if global startup `diagnostics` is false. Control
changes log mode/source/overrides. Global NV diagnostics remain unaffected.
Audits include:

- Capture freshness/engine frame, scene status, ambient rows and camera position.
- The current list's scanned/eligible/retained counts and four-light budget loss.
- Rejection counts for invalid data, unsupported shapes, inactive entries,
  room/portal/strict scope, unsupported source flags and negligible influence.
- Each retained light's opaque identity, position, decoded colour, radius,
  falloff and specular eligibility.
- Per-layer target colour handling, viewport, authored ambient, actor/manual
  gains, and captured forward ambient before/after manual RGB gain. The successor
  also reports clean-scene validity, projection scale/offset, copy status and bytes.
- Retained view-space light directions, distance, attenuation, irradiance proxy
  and N=(0,0,1) dot L.

These are **input/probe audits**, not sampled GPU pixel contributions, calibrated
radiance, engine shadow visibility or proof that a scene's key light is captured.
The reader still inspects only its existing candidate list and still excludes
unsupported/scoped lights. Other/shadow lists are not enumerated. Instrumentation
does not relax light selection or permit leakage through room boundaries.

## Rendering and validation boundaries

Quad b0 is now 288 bytes (272-byte legacy prefix plus scene visibility) and Environment b1 stays 352 bytes. Only the three
previously reserved ambientGain components carry diagnostic mode, source/flags
and exposure. Zero/unbound values retain normal shading at unity exposure. The
material-only shader flavor ignores these engine-buffer diagnostics.

Portable parser/worker/packing tests and actual D3D11 tests cover raw views,
opacity, diffuse/specular and ambient/direct sums, source isolation, flat normals,
actor-gain override, linear diagnostic exposure and zero-light lit output.
Disabled diagnostics retain the ordinary material response. Synthetic results
are not game captures, proof of engine-light correctness, performance
certification or artistic approval.

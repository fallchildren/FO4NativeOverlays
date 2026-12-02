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

Quad b0 stays 272 bytes and Environment b1 stays 352 bytes. Only the three
previously reserved ambientGain components carry diagnostic mode, source/flags
and exposure. Zero/unbound values retain normal shading at unity exposure. The
material-only shader flavor ignores these engine-buffer diagnostics.

Portable parser/worker/packing tests and actual D3D11 tests cover raw views,
opacity, diffuse/specular and ambient/direct sums, source isolation, flat normals,
actor-gain override, linear diagnostic exposure and zero-light lit output.
Disabled diagnostics retain the ordinary material response. Synthetic results
are not game captures, proof of engine-light correctness, performance
certification or artistic approval.

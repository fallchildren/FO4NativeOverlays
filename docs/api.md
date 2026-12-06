# NativeOverlays public contract

## Version and support boundary

The **2.0.0 contract baseline** defines the 28-function interface below. The
function signatures are unchanged from 1.0.0; material-channel semantics are not.
`NativeOverlays.psc` is the declaration reference and
[`api-v1.json`](api-v1.json) is the frozen signature/default baseline.

| Published runtime | Script contract | Overlay definitions | Runtime settings | Material ABI |
| --- | --- | --- | --- | --- |
| 1.0.0 | 28 functions below | Schema 1 | Settings schema 1 | 2 |
| 2.0.0 | 28 functions below | Schema 1 | Settings schema 1 | 3 |

Compatible later 2.x releases preserve this baseline, existing defaults and
supported schema-1 semantics. Extensions should be additive and documented against
the first release providing them; consumers requiring an extension check that
higher minimum release. A breaking contract requires a new major compatibility
boundary. Do not infer future feature support from ignored JSON properties.

Only `GetVersion()` is added for discovery: no capability, API-version or
schema-version getters. Published release documentation maps the single version
to API/formats. `GetVersion()` returns the same build string used by plugin
metadata; it is not a readiness query. Do not compare version strings
lexicographically. Development/custom builds are not certified merely by printing
a published version.

Supported integration target: **Fallout 4 1.11.240, F4SE 0.7.9 and the matching
address library**. Proton/DXVK has in-game evidence. Other runtimes/platforms,
physical device-loss recovery and general grading equivalence are not certified.
There is no public C++ provider ABI, Flash interface or automatic-NV scripting API.

## Presence check: do this before calling any function

F4SE itself is a prerequisite. Its existing native function
`F4SE.GetPluginVersion("NativeOverlays")` returns `-1` when the plugin is absent.
It returns the **packed numeric plugin metadata version**, not our version string.
For this plugin the layout is `(major << 24) | (minor << 16) | (patch << 4) | build`:
2.0.0.0 is **33554432**, and 3.0.0.0 is **50331648**.

```papyrus
Int installed = F4SE.GetPluginVersion("NativeOverlays")
If installed < 33554432 || installed >= 67108864
    Debug.Trace("[ExampleMod] NativeOverlays missing or incompatible; skip overlays")
    Return
EndIf
; Only now is the 28-function baseline safe to call.
Debug.Trace("[ExampleMod] NativeOverlays " + NativeOverlays.GetVersion())
```

Never use an unbound `NativeOverlays.GetVersion()` call to probe availability:
old/missing DLLs do not promise a safe default return. Install a matching DLL and
API PEX; a presence check cannot repair a missing/mismatched script file.

The [integration guide](integration.md) demonstrates this guard, hidden creation,
permissions and player-load handling. Recreate handles after load and resend your
mod's current policy; saved visibility must not be replayed blindly.

## Ownership, lifetime and scope

- Owner is a nonempty, case-sensitive namespaced key, at most 128 bytes and without
  control characters. It prevents accidental collisions, not hostile scripts.
- Maximum **16 owned instances total**, not 16 per owner. Creation returns a
  positive handle or zero. Handles are monotonically assigned and not reused during
  the process lifetime; exhaustion fails instead of wrapping.
- Every owned call requires the matching owner/handle. Stale or wrong-owner
  mutations return false without changing somebody else's overlay.
- Instances start **hidden, opacity 1**, with independent parameters, fades,
  permission state and rig targets. Breath/rain permissions default off; rain
  exposure defaults to 1. Automatic actor gain follows the definition initially.
- Handles/native instances are **not serialized**. Pre-load/new-game invalidates
  them; scripts recreate and reapply policy after load. Never trust a saved integer.
- Lower order draws first, ties use creation order. Layers retain JSON array order.
- Motion comfort controls, texture resources/cache and profiling are shared.
  Do not call shared operations every equipment tick or mistake them for owner-local
  controls. No anonymous/default-slot controls are exported.
- Session invalidation/release discards stale asynchronous publications. This
  contract does not certify every engine lifecycle/device path in game.

## Complete function reference

All functions are global native methods on `NativeOverlays`. Exact typed
signatures and Papyrus default arguments are in
[`NativeOverlays.psc`](../scripts/Source/NativeOverlays.psc).

### Version (1)

| Function | Result/meaning |
| --- | --- |
| `GetVersion()` | String build version; no rendering, I/O or availability probe. |

### Lifecycle, visibility and reload (5)

| Function | Result/meaning |
| --- | --- |
| `CreateInstance(owner, path)` | Positive handle, zero on failure. Bounded synchronous initial definition read/parse; textures prepare later. Parse failures are logged; no valid handle exists to query on failure. |
| `ReleaseInstance(owner, handle)` | Bool; immediately removes the instance and retires its work. Does not schedule a fade. |
| `SetInstanceVisible(owner, handle, visible)` | Bool; changes only this instance. Hiding is immediate and retains resources/state. |
| `FadeInstanceOpacity(owner, handle, target, seconds)` | Bool; real-time opacity 0..1. Nonpositive duration snaps; repeated target does not restart a fade. Does not toggle visibility/release the handle. |
| `ReloadInstance(owner, handle, path="")` | Bool acceptance, not commit. Empty path retries the latest requested path. A newer request supersedes an older one. |

A nonzero handle/successful request does **not** prove texture readiness or visible
pixels. Hidden/zero-opacity instances defer uploads. Show first to allow resource
progress; do not busy-wait in Papyrus. Fade-out followed immediately by release
will not display the fade: scheduling release is the consumer's responsibility.

Replacement parses off-thread and commits a complete resource set atomically.
Failure retains previous ready art, live owner/handle/order, permissions, current
fade and script overrides. Initial load has no old image to retain. Reload is not
an automatic file watcher. See [detailed reload semantics](instances.md).

### Appearance and permissions (8)

| Function | Result/meaning |
| --- | --- |
| `SetInstanceBreathEnabled(owner, handle, enabled)` | Bool; permission for breath-eligible layers. Disabling stops production and lets film dissipate. |
| `SetInstanceRainEnabled(owner, handle, enabled)` | Bool; native weather/cover sampling drives water. Disabling stops accumulation and lets it dry. |
| `SetInstanceRainExposure(owner, handle, exposure)` | Bool; extra script shelter factor 0..1, not an activation API or replacement for native weather. |
| `SetInstanceLightColor(owner, handle, slot, r, g, b)` | Bool; key 0/fill 1, finite linear RGB clamped 0..4, smoothed. Explicit powered-key override takes priority over automatic engine lighting. |
| `SetInstanceInteriorAmbient(owner, handle, r, g, b)` | Bool; finite linear RGB 0..4, smoothed, local to this rig. |
| `SetInstanceAutoLighting(owner, handle, enabled)` | Bool; enabling requires configured rawDark/rawBright actor calibration. Explicit disable also withdraws this instance's engine-lighting permission. This is distinct from global engine capture settings. |
| `SetInstanceParam(owner, handle, slot, value)` | Bool; slot 0..3 and finite float. With `scriptTint`, RGB is slots 0..2; this is not automatic NV control. |
| `RestartInstanceTimeline(owner, handle, layer)` | Bool; resets time for a valid zero-based layer index. |

Explicit rig/auto-light overrides survive definition reload; there is no override-
clear function in V1. Recreate the instance to return entirely to definition defaults.
Invalid slots/layers/handles are rejected. Use finite values; individual scalar
controls may clamp/normalize rather than fail. No per-frame Papyrus animation,
weather timers or engine equipment resolver is required.

### Ordering and queries (8)

| Function | Result/meaning |
| --- | --- |
| `SetInstanceOrder(owner, handle, order)` | Bool; signed order, default 0. |
| `GetInstanceOrder(owner, handle)` | Int; invalid also returns 0. Validate state if that distinction matters. |
| `GetInstanceState(owner, handle)` | Resource state listed below; visibility-independent. |
| `GetInstancePath(owner, handle)` | Current accepted/committed definition path, lexically normalized; empty for invalid. Initial definition acceptance is separate from first texture readiness. |
| `GetInstanceRequestedPath(owner, handle)` | Latest requested path, including a failed request; may retain caller spelling while pending/failed. Empty for invalid. |
| `GetInstanceReloadState(owner, handle)` | Replacement state listed below, independent of current resource readiness. |
| `GetInstanceLastError(owner, handle)` | Human-readable error, empty when clear; invalid reports a generic invalid-instance error. |
| `DescribeInstance(owner, handle)` | Human-readable diagnostic summary; invalid reveals no owner's definition. |

`GetInstanceState` values are stable lowercase tokens:

- `loading`: deferred/pending resources, uploads or retries;
- `ready`: all required resources prepared; not proof of visibility, successful
  hook execution or display output;
- `partial`: some layers prepared, remaining layers exhausted retries;
- `failed`: no layers prepared and retries exhausted;
- `invalid`: wrong owner, stale/nonpositive/missing handle.

`GetInstanceReloadState`: **`idle`, `parsing`, `preparing`, `failed`, `invalid`**.
Initial creation can be `idle` while resources are still `loading`. A failed
replacement can coexist with a `ready` current definition. Only complete required
sets render/replace; `partial` does not promise a partially drawn helmet.

Error descriptions, `DescribeInstance` and profiling reports are **not stable
machine-readable formats**. Do not parse their prose. A new accepted request clears
its prior request error; successful commit clears transient load errors. Creation
failure is zero + log, not a global `GetLastError()` call.

### Shared controls and diagnostics (6)

| Function | Result/meaning |
| --- | --- |
| `SetMotionIntensity(intensity)` | Bool acceptance; shared translation/roll scale 0..1. Zero clears history, not artwork. |
| `GetMotionIntensity()` | Float shared setting, not an instance value. |
| `ResetMotion()` | Bool acceptance; clear shared motion history, e.g. after teleport. |
| `ReloadTextures()` | Bool acceptance; global cache/resource reload and retry reset on drawable frames. Retains last-ready views while preparing, does not reparse JSON/change visibility, and does not wait for completion. |
| `SetProfilingEnabled(enabled)` | Bool acceptance; global opt-in CPU/GPU collection. True starts a fresh window; false stops while retaining results. No render-thread GPU waits. |
| `GetProfilingStats()` | Human-readable cached report; query support/failure/drop counts are explicit. No promise of GPU support or a stable parse format. |

These bools acknowledge the call, not completed GPU work or future successful
rendering. Profiling/capture is not required for normal operation. The separate
[diagnostics setting](settings.md) controls operational logging/inventory/audits;
profiling remains an explicit opt-in.

## Definition/texture contract and bounds

Schema 1 is documented in [overlay-format](overlay-format.md). Missing schemaVersion
means 1; explicit unsupported/malformed versions are rejected. Unknown top-level
keys are ignored, not an indication of support. `match`/`when` are reserved metadata,
not native equipment/menu/camera enforcement.

Recommended location: `Data/NativeOverlays/<consumer>/`. Paths are ordinary loose
filesystem paths; the reader does not sandbox them to that directory or directly
load BA2 members. Maps resolve relative to the definition and normalize lexically,
not by symlink/case canonicalization. Use consistent casing under Proton.

Key bounds: definition 1 byte..1 MiB, nesting 64, total JSON values 65,536, 32
layers, 16 named motion groups; path argument 4096 bytes, texture paths 1024 bytes.
Malformed definitions reject as a whole. Bounds may be increased in compatible
releases; do not rely on exceeding them.

DDS: single bounded 2D textures, up to 16384 per dimension, valid mip chains,
input file up to 64 MiB. No arrays/cubes/volumes. Linear normal XY is +X right,
+Y up with positive Z reconstructed; BC5_UNORM is recommended. Material channels are linear
ABI3: R specular strength, G smoothness, B environment reflection mask, A ambient
visibility. RG formats default mask0/visibility1. Material maps require a normal map. Normal and
material data cannot use sRGB views. Albedo follows its supported DDS/view colour
encoding; it is not automatically treated as linear data. See
[materials](materials.md), [glass](effects.md) and [resource bounds](resources.md).

Fixed current resource policy includes 64 DDS tickets, 64 MiB published CPU bytes,
16 definition jobs and 256 MiB estimated resident resource storage. Upload targets
are bounded but **not frame-time guarantees**; indivisible uploads can exceed a
target. Engine lighting/NV parameters, shader register layouts and internal structs
are not public ABI.

## Packaging your integration

Depend on the framework runtime rather than bundling/replacing its DLL, shader or
API PEX. Compile against its matching PSC declaration. Your package supplies your
bridge scripts, definitions, textures and any additional NV identities.
The old anonymous/development controls are not aliases for this owned interface.
Install matching framework files with the game closed; a version check cannot
repair mixed DLL/PEX releases. Never infer VM execution or successful drawing
from a request returning true.

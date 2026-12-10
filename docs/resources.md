# Textures, readiness and resource reload

## DDS contract

Textures are loose DDS files resolved relative to their definition. Supported
inputs are single 2D textures with valid mip chains, at most 16384 per dimension
and 64 MiB per input file. Arrays, cubes and volumes are not supported. Use
consistent paths/casing; paths are lexically normalized, not symlink-canonicalized
or sandboxed. BA2 members are not read directly.

Use appropriate colour encoding for albedo, and linear views for normal/material/
rain data. See [materials](materials.md) and [glass/rain](effects.md).
Declared resources are required; an invalid normal/material map is not silently
replaced while reporting success.

## Request versus readiness

`CreateInstance` returns a handle after a bounded synchronous definition read/
parse, not after DDS/GPU work. `GetInstanceState` reports:

| State | Meaning |
| --- | --- |
| `loading` | CPU preparation, upload, deferred hidden work or retries remain |
| `ready` | Required resources prepared; not proof that pixels reached the display |
| `partial` | Some layers prepared, remaining layers exhausted retries |
| `failed` | No prepared layers, retries exhausted |
| `invalid` | Wrong owner or stale/nonpositive/missing handle |

Only complete required sets are drawn/replaced; `partial` does not promise a
partly drawn image. Hidden/zero-opacity instances can defer GPU progress. Show
when appropriate and let the framework advance; do not busy-wait in Papyrus.

On replacement, a complete last-ready image remains active until a complete new
set can commit. Errors retain the old image and are queryable through
`GetInstanceLastError`. A failed first load has no previous image to retain.
See [instance reload](instances.md).

## Reload and retries

- `ReloadInstance(owner, handle, path)` reparses/replaces only that instance.
  Empty path retries its latest request, including a failed request.
- `ReloadTextures()` is global: retry/resource-cache reload, not JSON reparse,
  visibility change or completion wait. Last-ready views are retained while
  resources prepare.
- Files are not automatically watched. After repair, explicitly request the
  appropriate reload; exhausted automatic retries do not run forever.
- Failures have at most three attempts per layer, two seconds apart. Error text is
  for humans, not a stable parse format.

## Shader preparation

The external `layer.hlsl` is read and both shader stages are compiled by a
CPU-only worker, started during renderer installation. Render hooks poll an
immutable result; they never wait for `D3DCompile`. If preparation is still
pending at first use, the overlay waits without blocking the game frame. GPU
objects are still created on the render thread after bytecode is ready.

Source timestamp changes supersede the pending ticket. There is at most one
active compile and one coalesced latest request; an obsolete completion cannot
publish into the replacement. Failed results are retained rather than compiled
again on every frame. Device/session resets can reuse the same device-independent
bytecode. A missing file still uses the basic-artwork fallback. Source reads are
bounded to 1 MiB; runtime shader editing remains supported.

The `pipeline objects created` log separates background source/VS/PS preparation
from render-thread setup in milliseconds. Compilation off-thread removes one
known synchronous stall, not all possible loading cost: driver object creation,
the environment cube and indivisible DDS uploads can still take time.

### Persistent shader bytecode cache

The renderer caches successful DXBC under `Data/ShaderCache/NativeOverlays`.
Lookup, hashing, reflection, misses and
writes all run on the existing CPU worker, never the rendering hook. First
compilation and D3D/driver object creation still cost time; a warm cache does not
promise an instant overlay.

The SHA-256 recipe includes complete source bytes, entry point/profile, compiler
flags, the explicitly resolved compiler DLL's file digest and compilation policy.
Current compilation supplies no external macros and uses a null include handler:
external `#include` is unsupported and fails as before, not silently cached without
its dependencies. Adding include support requires dependency validation and a
cache-policy change. Records contain a recipe digest, bounded payload length and
SHA-256 integrity digest; cached bytecode also passes container, reflection,
stage/profile and applicable constant-buffer ABI validation. This is corruption
detection, not authentication of local mod files.

Five fixed entry slots (VSMain, PSMain, NVGlowPS, NVGlowMaskPS, NVHaloPS) hold at
most 8 MiB each: under 41 MiB total. Source edits replace those slots rather than
accumulating permutations. Missing, stale, oversized, partial or corrupt records
are misses. Unavailable compiler identity disables caching. Failed writes leave
successfully compiled shaders usable. Deleting the directory safely forces a
rebuild; cache hits do not change resource readiness, retries or shader hot reload.

Publication writes directly to the final slot with an exclusive Windows writer,
not temporary-file renaming. Readers may conservatively miss while another
process writes; integrity checks reject interrupted records. This follows the
MO2/usvfs caution in the [FO4 Community Shaders reference](https://github.com/northaxosky/fallout4-community-shaders/tree/f42784c6ebc946454fb829871eaee07d1fc278af/src/Utils/ShaderCache),
but does not claim certification across every mod-manager setup.

The `shader cache` log reports hits, misses, rejected entries, write failures and
worker I/O time. Generated caches are ignored by both repositories and absent
from explicit package allowlists. No absolute compiler path or source text is
stored in the record header.

## Budgets and limits

Current fixed queue policy includes 16 definition jobs, 64 DDS tickets and
64 MiB of published CPU DDS payload. Estimated resident resources default to
256 MiB; startup `residentBudgetMiB` accepts 256..1024 for a local ceiling, not a
reservation. See [settings](settings.md). Shared views count once. LRU retention
remains limited to 32 entries/128 MiB. These are format/mip estimates, not measured
driver VRAM.

In 3.1.1, if cache trimming is not enough for an upload, the renderer can reclaim
textures from hidden owned overlays or ones with both opacity and its target
at zero. It preserves their definitions, handles and permissions, and prepares
their art again when shown. It does not reclaim visible or fading-in overlays,
or owners with a replacement in progress. Camera/menu gating alone is not a
reason to reclaim textures.

Upload submission targets at most two creations, 8 MiB and 2 ms per pass. One
indivisible upload may exceed a target to make progress; these are **not hard
frame-time guarantees**. Scene copies/optical shading are additional work.
Keep texture dimensions and instance counts proportionate to your use case.

`SetProfilingEnabled` and `GetProfilingStats` provide optional shared cached
CPU/GPU/resource diagnostics. GPU timing may be unsupported or have unavailable/
dropped samples; reports are human-readable. Do not enable profiling or request
texture reloads every equipment update.

Hot DLL unload, archive-backed resources, mip streaming and configurable resource
budgets are not supported. Broad physical device-loss and performance behaviour
is not certified by the readiness states above.

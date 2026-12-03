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

## Budgets and limits

Current fixed policy includes 16 definition jobs, 64 DDS tickets, 64 MiB of
published CPU DDS payload and 256 MiB of estimated resident resources. Shared
views count once. LRU retention is limited to 32 entries/128 MiB. These are
format/mip estimates, not measured driver VRAM.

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

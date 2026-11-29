# Owned instances and definition replacement

Use the [integration guard](integration.md) before every framework entry point.
The [API reference](api.md) lists exact signatures and stable failure/state tokens.

## Ownership and lifetime

- `CreateInstance(owner, path)` returns a positive handle, or zero on failure.
  It accepts a definition, not an assurance that textures or visible pixels exist.
- Owner keys are nonempty/case-sensitive, at most 128 bytes without controls.
  They prevent accidental collisions, not hostile scripts.
- There are at most 16 owned instances total. Handles increase monotonically and
  are not reused during the process lifetime.
- Mutations require the matching owner/handle. Wrong-owner/stale mutations fail
  without affecting another mod; queries return their documented invalid values.
- New instances start **hidden, opacity 1**, with rain/breath permission off.
- Native instances are not serialized. Pre-load/new-game invalidates handles;
  recreate and resend current policy after load. Never trust a saved integer.
- Lower draw order comes first; ties use creation order. Layers retain JSON order.
- Visibility, opacity, parameters, rig targets and effect permission are local.
  Motion comfort controls, texture/cache operations and profiling are shared.

## Reloading one definition

```papyrus
; Empty path retries the latest requested path, including a failed replacement.
Bool accepted = NativeOverlays.ReloadInstance(owner, handle)
Debug.Trace(NativeOverlays.GetInstanceReloadState(owner, handle))
Debug.Trace(NativeOverlays.GetInstancePath(owner, handle))
Debug.Trace(NativeOverlays.GetInstanceRequestedPath(owner, handle))
Debug.Trace(NativeOverlays.GetInstanceLastError(owner, handle))
```

`true` acknowledges a queued request, not completion. Replacements parse on a
bounded worker and prepare required resources before a whole-set commit. Hidden/
zero-opacity instances may parse while deferring uploads/commit. A newer request
supersedes an older one; release/session invalidation discards stale work.

`GetInstanceReloadState` returns `idle`, `parsing`, `preparing`, `failed` or
`invalid`. It is separate from [resource readiness](resources.md): creation may be
`idle`/`loading`, and a failed replacement may leave a `ready` current image.

`GetInstancePath` identifies the accepted/committed path; requested path keeps
the latest request, including a failed one. Accepted paths normalize lexically;
pending/failed requests may retain caller spelling. Neither is a filesystem
canonicalization/security boundary.

Only a complete required texture/layer set replaces the old set. Missing,
corrupt, invalid or over-budget resources keep the previous ready image.
A failed initial load has no old image to retain. A new accepted request clears
its prior error; successful commit clears transient load errors.

Commit preserves owner/handle, order, visibility, current fade, parameters,
permissions, exposure and live effect state. Script rig/auto-light overrides
survive; there is no public clear-override method, so recreate for defaults.
Removing required actor calibration while scripted auto-lighting remains enabled
is rejected. Matching-index/texture/timeline layers retain time; changed timelines
restart. Unchanged motion profiles retain springs; changed profiles reset.

`ReloadTextures()` is global resource retry/reload, not JSON reparse. Use
`ReloadInstance` for a definition change or failed definition request. Neither
operation is an automatic file watcher, managed cross-fade or readiness wait.

## Visibility and diagnostics

Hiding retains the instance; release immediately removes it. For a visible fade,
do not immediately hide/release. Your mod schedules later cleanup; see
[transitions](transitions.md).

Use `GetInstanceState`/`GetInstanceReloadState` for machine decisions. Error,
`DescribeInstance` and profiling text is human-readable, not a stable parse format.
There are no per-instance motion-comfort overrides or public C++ provider hooks.

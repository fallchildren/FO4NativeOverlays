# Instance opacity transitions

Use the owned-instance API after the [dependency guard](integration.md):

```papyrus
; A valid instance starts hidden at opacity 1. Prepare and show it for a fade-in.
NativeOverlays.FadeInstanceOpacity(owner, handle, 0.0, 0.0)
NativeOverlays.SetInstanceVisible(owner, handle, true)
NativeOverlays.FadeInstanceOpacity(owner, handle, 1.0, 0.2)

; Later: fade out, but do not immediately hide or release if the fade should show.
NativeOverlays.FadeInstanceOpacity(owner, handle, 0.0, 0.2)
```

Targets clamp to 0..1. Nonpositive durations snap; repeated targets do not restart
an active fade. A changed target starts from the current interpolated opacity,
without a jump. Native code advances the transition; no Papyrus animation loop
is needed. Nonfinite targets normalize to zero; nonfinite durations snap. Durations
are capped at one hour. Pass finite values rather than relying on normalization.

- `SetInstanceVisible(..., false)` hides immediately, retaining state/resources.
- Opacity zero stops drawing but is not a visibility toggle or release.
- `ReleaseInstance` immediately removes the instance; it does not schedule a fade.
- Your mod schedules a later hide/release if needed. There is no public opacity
  getter or completion callback; do not parse `DescribeInstance` for animation.
- Time follows clamped render wall time, including menus where rendering runs,
  rather than gameplay time. State is not serialized across game loads.
- Fading two independently owned instances can produce a caller-managed
  cross-fade; the framework does not schedule or retire them automatically.

For per-layer opacity animation, use [timelines](timelines.md). Texture alpha,
layer opacity, instance opacity and timeline opacity multiply rather than replace
one another.

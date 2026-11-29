# Opacity animation timelines

Initial timeline support is deliberately narrow: a per-layer opacity multiplier,
with keyframes in seconds, linear/smooth interpolation, looping or one-shot.

```json
{
  "texture": "blood.dds",
  "depth": 0.3,
  "motionGroup": "glass",
  "opacityTimeline": {
    "easing": "smooth",
    "loop": false,
    "keys": [
      { "time": 0.0, "value": 0.0 },
      { "time": 0.1, "value": 1.0 },
      { "time": 5.0, "value": 0.0 }
    ]
  }
}
```

The example needs a matching `glass` motion profile in the containing definition.

- First key must be at zero; times must increase strictly, within 0–3600 seconds.
- 1–128 keys; finite numeric values are clamped to opacity 0–1.
- Easing is `linear` or `smooth` (smoothstep per segment).
- Looping requires positive duration and wraps at the final key. Match endpoint
  values if the loop should be seamless. One-shots hold the last value.
- An absent timeline multiplies opacity by one; a declared empty key list is invalid.
- Final alpha is texture alpha × layer opacity × instance opacity × timeline.
- Timelines autoplay when textures are ready and the instance is visible at
  nonzero opacity. Hidden/zero-opacity/unloaded layers do not advance.
- Timeline time follows clamped render wall time, not gameplay time. Like fades,
  it may advance while menus render. Gameplay pause policy remains future work.
- `RestartInstanceTimeline(owner, handle, layerIndex)` resets a layer's time to
  zero. It does not change visibility, instance opacity or reload resources.
- Creation starts timeline time at zero. Hiding pauses advancement; showing resumes.
  `ReloadTextures()` retains time. Use `RestartInstanceTimeline` for an explicit restart.

Not yet supported: arbitrary target properties, named clips, animation state
machines, event dispatch tracks, playback speed, explicit pause/resume, atlas or
texture-array flipbooks. This is a foundation, not the complete animation system.

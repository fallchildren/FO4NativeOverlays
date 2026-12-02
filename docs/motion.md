# Motion and animation

NativeOverlays samples camera/movement state and advances its own motion. Your
mod chooses profiles; it should not send per-frame Papyrus transforms.

## Profiles and attachment

Root `motion` supplies defaults. Up to 16 named `motionGroups` inherit it and
override individual fields; a layer selects one with `motionGroup`. Names are
case-sensitive; unknown groups are rejected. Empty/absent selects root motion.

```json
{
  "motion": { "turnLag": 0.12, "gain": 0.004, "maxOffset": 0.015 },
  "motionGroups": {
    "glass": { "gain": 0.006 },
    "rim": { "gain": 0.002, "rollGain": 0.003 }
  },
  "layers": [
    { "texture": "lens.dds", "motionGroup": "glass", "depth": 0.6 },
    { "texture": "grime.dds", "motionGroup": "glass", "depth": 0.6 },
    { "texture": "rim.dds", "motionGroup": "rim", "depth": 0.2 }
  ]
}
```

Attached surfaces should share a group and depth. Groups have independent spring
state but do not reorder layers or create per-pixel depth-map parallax. Array
order controls occlusion. Higher `depth` scales motion more (0..4).

| Property | Default | Bounds/meaning |
| --- | --- | --- |
| `turnLag` | .04 | 0..2 seconds spring smoothing; zero snaps, not disables |
| `gain` | .004 | 0–0.1 translation gain per radian/second |
| `maxOffset` | .015 | 0–0.05 screen fractions before depth scaling |
| `locomotionGain` | 0 | 0–0.02 velocity-driven motion |
| `accelerationGain` | 0 | 0..1 additional bounded acceleration/braking response |
| `landingGain` | 0 | 0..1 additional bounded landing response |
| `rollGain` | 0 | 0–0.1 turn-to-roll gain; zero disables |
| `maxRoll` | .01 | 0–0.05 radians before depth scaling |

`sprintBob`, `hitKick` and `fireKick` are reserved parsed fields, not implemented
controls. Do not infer support merely because a property parses.

`oversized: true` (default) provides geometric overscan for motion; it crops some
artwork to avoid exposed screen edges. `oversized: false` keeps a layer fixed.
Use matching canvas/anchor settings on attached surfaces; `cover` preserves
aspect by cropping, whereas `fill` stretches.

## Comfort and resets

After the [dependency guard](integration.md), `SetMotionIntensity(0..1)` sets a
**shared** translation/roll comfort scale. Zero clears motion and leaves static
overlays visible; it does not stop rain/breath. `GetMotionIntensity` reads it.
`ResetMotion()` clears shared history after a scripted teleport, for example.
Do not repeatedly call shared controls as per-instance equipment policy.

Camera/menu/load transitions and large discontinuities also reset history.
This is bounded visual motion, not calibrated physical helmet simulation.
FOV-based motion-gain normalization and gameplay hit/fire input are not part of
this contract. Optional [near-eye FOV projection](view-projection.md) separately
magnifies/crops a complete stack during camera zoom; it does not change motion
parameters or the resting frame.

## Animation

Use [opacity timelines](timelines.md) for layer keyframes and
[instance transitions](transitions.md) for fades. These advance natively without
Papyrus animation timers. They use render wall time rather than gameplay time.

# Camera projection: material view rays and near-eye FOV following

This working-tree successor separates two changes. Neither requires new DDS,
texture bindings or constant-buffer size changes. Real-game validation, shimmer
and timing remain necessary; synthetic checks are not artistic approval.

## Perspective material viewing

Normal-lit surfaces reconstruct the direction toward the eye from their final
clip-space position and the validated camera projection:

```
V = normalize(((projectionBias - clipXY) / projectionScale, +1))
```

Clip +Y is up. This is the negative of a camera ray pointing into -Z. It is not
derived from source UV: motion, roll, anchoring and FOV projection must not pin the
viewer direction to artwork coordinates. The vertex shader passes final clip XY
in an internal interpolator; no application vertex input is added.

GGX uses N·V, the light/view half-vector and V·H. Indirect reflection uses
`reflect(-V,N)` and view-dependent Fresnel. Back-facing specular is rejected rather
than rescued by an artificial grazing minimum; colour coverage is unchanged.
Missing/unsupported camera projection retains the parallel +Z compatibility path.
Projection transport is independent of whether the optional reflection texture
fits, so losing that texture does not change direct highlights back to parallel.

Normal-lit components carry internal material-lighting tag 2. Quad b0 remains
288 bytes (including the scene-visibility extension), Environment b1 352 bytes, material ABI 2 and glass ABI 3. Glass/rain/NV
functions are unchanged. Normals remain +X right/+Y up/+Z toward the viewer in
camera axes, not a per-pixel tangent frame.

This does **not** reconstruct surface position, section thickness, parallax or
contact/head/helmet shadows. Local-light direction/attenuation are still evaluated
at the captured eye, and the four ordinary-unshadowed-light limit is unchanged.
A geometrically flat face is not guaranteed to read as deep construction merely
because its highlights now vary with viewing direction.

## Optional near-eye projection

Ordinary definitions remain screen locked. A head-mounted stack can opt in:

```json
{
  "projection": { "referenceHorizontalFov": 80 },
  "layers": [
    { "texture": "lens.dds", "glass": {} },
    { "texture": "grime.dds" },
    { "texture": "helmet.dds", "normalMap": "helmet-normal.dds", "lighting": true }
  ]
}
```

The reference is the **unzoomed horizontal camera FOV**, in degrees, within
20..160. It is explicit, never learned from a first frame that might already be
in ADS. Configure it for the user's normal world view, not the separate weapon
viewmodel FOV. Changing that normal FOV requires updating the reference.

For supported perspective with matching target aspect:

```
scale = tan(referenceHorizontalFov / 2) / tan(currentHorizontalFov / 2)
```

Current scale comes from the actual camera projection, not an aiming button,
weapon type or guessed configured zoom. It follows the camera transition without
adding another lag/smoothing animation. The entire definition's rectangles are
uniformly scaled about the optical centre after existing motion/overscan. Thus
helmet, glass, dirt and breathing surfaces crop together while retaining authored
motion relationships. No world camera matrix or game HUD is modified; keep any
screen-locked readouts in a separate definition. This first version assumes a
stable optical centre across zoom; it is not general reprojection for arbitrary
per-frame optical-axis shifts or projection jitter. Material eye rays still
honour the current projection offsets independently.

At the reference FOV (within floating-point tolerance), the operation is an exact
identity. Releasing aim recalculates the resting rectangle, not an accumulated
inverse transform. Zoom never fades alpha or translates the camera/head.

Only magnification/cropping is supported in this first version. Wider-than-reference
views keep scale 1, so a sprint/wider FOV cannot expose unauthored outer edges.
Invalid/stale projection, mismatched aspect or unsupported mode also stays neutral.
The current native projection source is the optional verified engine capture;
`engineLighting: true` and a supported capture layout are required. The material-only
build has no native camera source and remains neutral. This is not a calibrated
physical visor or an implementation of FOV-based *motion gain* normalization.

## Checks

Portable tests cover parser bounds, explicit reference, exact rest/release,
optical-centre Y convention, HUD default isolation, aspect rejection, missing
projection and widened-FOV edge safety. Actual-HLSL probes check off-centre GGX
against an independent double-precision reference, X/Y peak signs, shifted optical
axis, same-ray zoom invariance, indirect N·V, backfaces, black light, G, AO and alpha.

Coverage-only tests use DDS alpha independently of colour and shading. Fewer
helmet pixels while aiming represent projection cropping, not an opacity fade.
Synthetic scene fixtures do not establish game exposure, shadow visibility or
performance.

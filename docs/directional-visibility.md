# Directional visibility

An optional normal-lit layer feature attenuates direct sources using an authored
visibility field. It does not change colour coverage, ambient visibility or
indirect reflection. Native light eligibility and the four-local-light limit
remain unchanged. No external shader framework is required.

## Interval atlas

```json
"directionalVisibility": {
  "encoding": "interval-atlas-v1",
  "roi": [0.28, 0, 0.42, 0.13]
}
```

ROI coordinates are original source UVs, finite, ordered and within0..1. Glass,
unlit layers, missing material maps, unknown encodings and invalid ROIs fail
validation. Material-channel semantics remain ABI3.

The linear DX10 RGBA8_UNORM atlas occupies material slot t2. Its upper rectangle
contains material mip levels; its lower mip-zero rectangle contains the geometry
field. Explicit trilinear material sampling respects original mip dimensions.
The geometry uses64 azimuth samples in eight columns of260x148 tiles, each with
256x144 spatial samples and two-pixel gutters. RGBA stores two blocked polar-angle
intervals in units of pi. Unsupported coordinates/directions are neutral.

DDS reserved words at offsets32..72 are:
`DVAT, 1, originalWidth, originalHeight, 256, 144, 2, 64, 8, 2080, 1184`.
The texture is originalWidth by twice originalHeight with a complete mip chain.
CPU validation checks tags, format, dimensions, layout and exact payload length,
including cached resources. The shader requires
`NATIVE_OVERLAYS_DIRECTIONAL_VISIBILITY_ABI 1`.

Two filtered geometry reads are used for each nonzero direct source within the
ROI. Inverse roll follows the normal convention. Pixel-footprint filtering is
anti-aliasing, not a physical area-light penumbra. Complex multi-interval geometry
can exceed this encoding's two-interval representation.

## Resources and controls

Atlases are required material resources using normal worker/upload/cache bounds
and atomic set preparation. Optional reflection storage yields first under
allocation pressure. No residency caps are raised by enabling visibility.

The owner-scoped developer control `directionalVisibilityOff` bypasses direct
visibility only. It does not alter source selection, material ambient visibility,
actor gain, optics or projection. See [material diagnostics](material-diagnostics.md).

For height-field encoding, see [height shadows](height-shadows.md). Neither
encoding reconstructs room/head occlusion or arbitrary overlapping surfaces.

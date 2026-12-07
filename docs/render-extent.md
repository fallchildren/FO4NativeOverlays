# Active scene extent and upscaling

## Development candidate — awaiting in-game verification

Fallout's logical scene target can have an output-sized allocation while an
upscaler uses only its top-left render region. Drawing the overlay over the full
allocation then letting the upscaler enlarge that region magnifies the artwork
from the top left. This is separate from motion overscan and camera FOV.

At Render_UI entry, `SelectRenderExtent` inspects the incoming D3D11 viewport.
A single zero-origin viewport, no larger than the selected target and matching
its aspect ratio within pixel rounding, supplies the active dimensions. They
are read afresh every draw, not inferred from an FSR/DLSS quality-mode number.
Fractional dimensions round to pixels for private captures. Nonzero origins,
multiple viewports, invalid sizes and unrelated-aspect viewports retain the
legacy full-target dimensions; arbitrary third-party viewport layouts are not
supported by this candidate.

All related work uses the selected active size:

- Geometry, motion, projection, glow fields and the overlay draw viewport.
- Private glass/night-vision scene copies, cropped before normalized sampling.
- Material scene copies, cropped **before** reflection mip generation, so stale
  allocation padding cannot darken or colour the reflected scene.

Only private resources are resized; the engine's allocation, mapping, target
and upscaler settings are not changed. The draw's state guards restore the incoming
viewport/targets after rendering. Full-sized MSAA retains its resolve path;
subrectangle MSAA scene captures fail closed (no invalid partial resolve).

The `pre-HUD draw` log records allocation, selected active extent, and observed
viewport on the first draw and whenever the selected extent changes.

## Verification

`make test` includes native/Quality/Performance/Balanced-like extent selection,
resizing, invalid/multiple/nonzero viewports, NaN and infinity cases.
`make native` compiles the production renderer. `make check-shaders-d3d` compiles
and reflects the real shader ABI; by default it is **compile-only**.

The optional fixture-backed D3D preview harness additionally checks production
MaterialScene capture with a black active region and bright unused padding:
its smallest reflection mip must stay black, and a subsequent full-sized
capture must include the padding again. Run that harness without `--compile-only`
and with `--root PATH` pointing to an existing preview fixture. It requires
consumer artwork and is not part of the asset-independent release gate.

In-game verification is still required: compare identical first-person views at
native AA and upscaled Quality/Performance; inspect the centre buckle and lower
mask, HUD placement, dry/wet refraction, NV and motion. Start with the existing
fixed-frame diagnostic definition, then restore the authored motion definition.
No release should claim upscaler compatibility based only on the synthetic test.

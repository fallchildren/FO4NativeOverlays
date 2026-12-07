# Worked glass-artwork authoring example — development candidate

This is a repeatable workflow, not a claim that one texture or calibration suits
all mods. The NCR example is under in-game review; do not call it a validated
release preset yet. It separates artwork, layer coverage, lighting, and the
optional readability safeguard.

## Start with the asset, not a shader workaround

1. Author RGB as **straight/unassociated sRGB colour**. Alpha is **linear
   coverage**, not brightness. Do not gamma-correct alpha or multiply RGB by it
   on export. The renderer converts colour as needed and premultiplies once at
   the end. Premultiplying the file as well can cause dark edges/faint artwork.
2. Inspect alpha on a checkerboard AND composite over representative dark,
   midtone and bright backgrounds. Inspect the final display-size mip too;
   a beautiful 5K image can lose thin scratches when downsampled to 720p.
3. Keep lighting/pigment in RGB and shape/coverage in alpha. Raising texture
   alpha is not the same as making its RGB lighter. Neither should be used to
   compensate silently for a wrong colour-space conversion.
4. Check the texture loader/format: avoid decoding sRGB twice. NCR's current
   DXT5 colour maps use ordinary UNORM sampling; colour decoding happens in the
   shader for linear output. Data maps such as normals are a separate contract.

### Why NCR's grime disappeared

In the original grime, among pixels with alpha > .03, median alpha is about
.07. Authored layer opacity .7 and baseline .25 yield about .012 coverage in
very dark views, before contrast limiting. Brown pigment can also become close
to the dark background after scene lighting. Increasing a common baseline by
five percentage points hardly addresses either problem.

The development example therefore tunes grime and cracks separately. It also
reauthors assets reproducibly rather than hiding asset-specific compensation
inside Native Overlays. Original source DDSs are retained until acceptance.

## Opt-in framework controls

Ordinary artwork can use:

```json
{
  "texture": "glass-grime.dds",
  "opacity": 0.7,
  "lighting": true,
  "sceneVisibility": { "minimumCoverage": 0.75 }
}
```

`minimumCoverage` is a finite number in [0,1], default .25. It controls the
low-light **coverage multiplier**, NOT minimum final alpha. Texture alpha,
layer opacity and the contrast cap still apply. `{}` and `true` select defaults;
`false`/omission retains the original rendering path. Unknown object keys and
invalid values fail parsing instead of becoming silent no-ops.

The draft NCR crack layer uses `.45` independently of the grime's `.75`.
These are example calibrations, not required settings for other mods.

Opted-in artwork uses scene light instead of actor RGB dimming. Manual gain/tint
still works. Solid helmet lighting and other layers are not changed. The shared
snapshot is taken before the contamination group. Missing snapshot is transparent.
The current safeguard bounds each layer's channel contribution to 25% of the
original scene channel + .0008 in linear light. Multiple layers can accumulate;
this is not a bound on the whole frame. See [scene-visibility.md](scene-visibility.md)
for the exact response, render-stage restrictions and tests.

This mode is an **artistic readability treatment**, not a physically based glass
BRDF. It currently supports normal-blend ordinary artwork only: no normal maps,
optical glass, breath, blood, or additive/multiply blend. Use existing material
and glass features for those jobs. A mod wanting unchanged authored lighting
should omit this option entirely.

## Reproducible NCR asset study

From the NCR checkout, with developer dependencies Pillow and numpy:

```sh
python tools/preview_glass_authoring.py --out /tmp/ncr-glass-study
```

The output directory must be new and outside canonical Data. The tool writes:

- Editable straight-alpha draft PNGs, leaving the source DDSs untouched.
- `recipe.json`: input/output hashes, alpha statistics, colour gains and
  coverage settings.
- `contact-sheet.png`: current assets/response, alpha-only changes, and the
  combined authoring draft on three synthetic backgrounds.

Draft alpha follows `1-(1-alpha)^strength`, preserving transparent/opaque
endpoints and spatial ordering. Pigment gain is applied to linear RGB and
encoded back to sRGB, independently of alpha. Grime uses strength 4 and colour
gain 3; cracks use 1.5 and 1.5. These provisional values need visual approval.
The contact sheet is a CPU study, not a game screenshot: it cannot reproduce
Fallout exposure, tone mapping, temporal upscaling, optics or camera motion.

For runtime DDS export, `tools/export_glass_dds.py input.png output.dds` in the
NCR checkout uses Pillow + ImageMagick to encode and validate each BC3 mip,
including a full chain for non-power-of-two images. ImageMagick's direct DDS
writer omitted that chain on these inputs despite requesting mipmaps; this
was caught before installation. The exporter refuses to overwrite an existing
output. Preserve straight RGB/alpha, regenerate the mip chain,
use an alpha-capable format, and compare the DECODED export with the PNG. Record
compression settings, dimensions, mip count, source provenance and hashes. Do
not update an approved asset manifest merely to silence a mismatch: review and
accept the actual changed artwork first.

## Acceptance matrix before a public example

- Same-save indoor, outdoor and bright-window comparisons, initially NV off.
- Slow turns, motion, thin geometry, HUD and scope/menu transitions.
- Dark grime AND bright scratches, inspected independently and together.
- Native resolution and supported upscaling modes; inspect display-size mips.
- NV on/off and first/third person separately. Do not claim NV grading is fixed
  from an NV-off glass test.
- Restore baseline files to confirm changes are from this candidate, not an
  unrelated scene/exposure change.

Framework tests exercise parsing, disabled-path compatibility, shader contracts,
snapshot encodings, dark coverage and actual GPU compositing bounds. These prove
mechanics, not aesthetics. Publish the example assets/recipe/definition together
only after the visual matrix passes.

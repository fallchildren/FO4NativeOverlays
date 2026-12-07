# One-shot glass readability study (developer-only candidate)

This diagnoses the experimental sceneVisibility path; it does not change its
appearance or the public Papyrus API. It is not a continuous profiler.

## Arming and capture

Both runtime `diagnostics: true` and an explicit file named `ARM` under
`Documents/My Games/Fallout4/F4SE/NativeOverlays-captures/` are required. The
Documents location uses the Windows shell's personal-folder API, including its
redirection. No contents or output paths are read from ARM. Removing it disables
new captures within one second. No ARM is shipped in a mod package.

While the game owns the foreground window, tap **F12** (Steam's default screenshot
key). A rising edge requests one study of the first supported visible
sceneVisibility instance and up to two layers of that same instance. The key is
observed, not consumed or rebound. A held key does not repeat; at most FOUR
requests per process lifetime, including failed attempts. Requests within 2.5 seconds
of the last accepted one are ignored to prevent bursts from exhausting the limit.
Wait at least three seconds between captures. Menus/no visible supported layer expire a request after ten
seconds. Modified Steam keybindings require using F12 separately for the study.
Check `scene study:` lines in NativeOverlays.log if no study appears: Steam/Wine
input interception may prevent observing the key; do not assume missing output
means invisible grime.

When keyboard forwarding is unreliable, an operator with access to that same
folder can create an empty `REQUEST` file while the player holds the viewpoint.
The game polls once a second with diagnostics and `ARM` enabled, consumes the
file, and uses the same cooldown and process cap as F12. Requests older than
15 seconds are discarded; no file contents are read. Only create a request while
the player is ready. This path does not require the game to own the foreground.

## Frame-order study

With the same `ARM` and diagnostics prerequisites, create `ORDER` instead of
`REQUEST`. This uses the same expiry, cooldown and request cap. It copies up to
four existing resources in one frame, without drawing or changing render state:
logical scene at UI entry (before visor), logical scene and swapchain output
at UI exit, and swapchain output at Present. Compare NV off/on from the same
viewpoint to bracket where stock NV and the HUD appear. A checkpoint is a read
of a named resource, not proof it was written at that stage: UI-exit output can
still contain older pixels. The two endpoint copies are required, and missing
optional views are marked unavailable. Per-stage JSON records format, allocation,
and active extent when known; only the UI-entry crop is known explicitly.

## Recorded data

Each uniquely named capture directory contains:

- `scene.dds`: original clean snapshot used by sceneVisibility, retaining its
  typed view's format (including packed R11G11B10 float). Not a display screenshot.
- `scene.json`: extent, view format, shader sample encoding, capture UTC/tick and
  draw-point enum (0 Present / 1 BeforeUI / 2 AfterUI; see DrawPoint.h).
- `layer-N.dds`: full-resolution float32 RGBA, re-running the EXACT bound shader,
  resources and constants into an isolated target with blending off. RGB is
  **premultiplied foreground**, alpha is the shader's actual final coverage.
  This distinguishes coverage from colour without guessing from a screenshot.
- `layer-N.json` and `.constants`: texture, owner:handle instance identity and
  raw matching 288-byte Quad constants. Not a complete resource/shader archive;
  preserve matching assets/shader/installed manifest alongside the study.
- `complete.txt`: written only after every queued image saved successfully.
  Ignore incomplete batches when drawing conclusions.

The extra draw restores OM render targets, depth view, blend factors/state and
sample mask. Original target pixels are not modified; this is checked in the
real D3D offscreen test for structural and artwork shaders. No shader/Quad ABI
changes. CPU analysis reconstructs blends from these planes; final hardware
quantization, game exposure, tone mapping and later post effects are not copied
into that reconstruction and must be compared with the Steam screenshot.

## Bounds and lifecycle

Maximum two shader planes plus one scene per request, <=2048 pixels per axis,
known uncompressed typed formats, single mip/array/sample. Unsupported copies
fail closed. Staging plus scratch plane uses a separate 128 MiB diagnostic cap
(outside normal resident texture accounting). Four requests may occupy several
hundred MiB on disk; delete/archive studies manually. Readbacks poll with
DO_NOT_WAIT, with a ten-second deadline. File writes are bounded but synchronous:
expect a possible one-off capture hitch, NOT representative steady-state frame
performance. Load/device invalidation releases the pending batch; the lifetime
request cap does not reset. No repeated disk retries and no automatic cleanup
of evidence. Disarm when finished.

## Offline analysis

In the NCR checkout, with Python/Pillow/numpy:

```sh
python tools/analyze_scene_study.py /path/to/capture /path/to/NEW-analysis-folder
```

The analyzer validates the raw DDS layout, decodes packed HDR, checks actual
alpha, reports luminance/coverage/foreground/delta percentiles, and produces
scene, alpha, foreground, individual composites, combined composite and
magnified-delta reference images. It refuses to modify the original capture or
reuse an output folder. Nonfinite scene values are counted in the report.
Previews use a simple linear-to-sRGB transfer, NOT Fallout's display processing.
Use indoor/outdoor captures plus Steam screenshots to investigate the sample
space, alpha floor and pigment response separately. Do not equate actor light,
linear HDR luminance and perceived display brightness.

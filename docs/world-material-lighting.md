# World and material lighting

Normal-lit overlays use captured engine lighting when a fresh valid environment
buffer is available. Authored lighting supplies the fallback. Material channels
are defined in [materials](materials.md).

## Ambient

Directional ambient is decoded with `pow(max(encoded, 0), 2.2)` without clipping
HDR values. Valid captured ambient replaces fallback ambient; a valid black
sample is not treated as missing. Shared manual RGB affects captured ambient;
the actor light estimate is not applied as another exposure multiplier. Explicit
scripted local ambient and powered key/fill remain independent authored inputs.

Missing, stale, disabled or unbound capture falls back to authored ambient and
its actor/manual controls. Actor gain also retains its independent glass meaning.

## Direct lighting

Eligible sun and local inputs use the view-space basis shared with material
normals. At most four eligible local lights are retained. Light selection
does not include all light sources. On Fallout 4 1.11.240, NativeOverlays 3.1.0
can admit unshadowed room point and box lights on a positive main-camera room
match. Portal visibility alone is not enough. Local attenuation approximates
near-eye illumination; it does not reconstruct each pixel's world position.

On verified outdoor frames, 3.1.0 blends three samples of the stock near sun
shadow cascade across the overlay. In 3.1.1, each probe filters nearby depth
comparisons to reduce shimmer from thin shadows such as tree branches. The filter
uses only the current frame and narrows near cascade boundaries. It attenuates
only direct-sun diffuse and specular light. If either side sample is invalid,
it uses the center; if the center is unavailable, the original direct sun
response is retained. See
[materials](materials.md#lighting) for details.

Optional directional visibility attenuates direct radiance. Its height-field and
interval encodings are local surface approximations, not room occlusion or a
complete opaque helmet shell.

## Reflections and resource ownership

The production material response uses an authored world-space cubemap, with
specular strength, smoothness, environment mask and ambient visibility. Missing
cube data produces no cubemap term. Ambient specular remains a separate response.
Neither is a live reflection capture of the current room.

The renderer also supports an owned forward-view scene snapshot for diagnostic
and alternate-shader paths. It is not proof of room-wide reflection coverage.
The optional snapshot is capped at 64 MiB logical size within the 256 MiB tracked
texture budget, and yields to required textures and optical allocations.
Unsupported formats, projection or allocation fail closed. Colour copies cannot
reconstruct unseen light sources or establish shadow visibility.

## Limits

Engine lighting inputs do not establish parity with the game's full world-mesh
material/composite pipeline, exposure or tone mapping. Emissive fixture artwork
and the actual light records can have different locations. Diagnosing direction
requires matching light vectors and material normals, not image brightness alone.
The material dark-readability terms are artistic illumination, not captured light.

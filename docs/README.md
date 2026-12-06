# NativeOverlays — documentation for mod authors

These pages describe using NativeOverlays from an independent Fallout 4 mod.
The framework supplies rendering and native sampling; your mod supplies its
content and gameplay policy.

## Start here

1. [Integration](integration.md): dependency/version guard, script header,
   instance creation and recreation after loading.
2. [Overlay format](overlay-format.md): schema-1 JSON and DDS layer definitions.
3. [Papyrus API](api.md): the complete 28-function contract.
4. [Materials and lighting](materials.md): texture channels, material ABI3 and
   engine-lighting limits.

## Authoring and behaviour

| Reference | Covers |
| --- | --- |
| [Instances](instances.md) | Ownership, lifetime, draw order and definition replacement |
| [Materials and lighting](materials.md) | Normal/material channels, lighting and reflections |
| [World and material lighting](world-material-lighting.md) | Engine ambient/direct capture and reflection limits |
| [Directional visibility](directional-visibility.md) | Optional interval-atlas direct visibility |
| [Height shadows](height-shadows.md) | Optional height-field direct visibility |
| [Material diagnostics](material-diagnostics.md) | Owner-scoped developer views and lighting audit |
| [Glass, rain and breath](effects.md) | Aperture masks, shared rain maps, weather permissions and condensation |
| [Motion](motion.md) | Root/named profiles, attachment and comfort controls |
| [Timelines](timelines.md) | Per-layer opacity keyframes |
| [Transitions](transitions.md) | Instance fades and caller-managed release/cross-fades |
| [Textures and resources](resources.md) | DDS bounds, readiness, cache/reload semantics and errors |
| [Automatic night vision](night-vision.md) | Supported sources and additional exact identities |
| [NV interior glow prototype](night-vision-glow.md) | Opt-in NV-driven material illumination, not bloom |
| [Runtime settings](settings.md) | Startup settings, defaults and diagnostics |

The authoritative typed declarations are in
[`NativeOverlays.psc`](../scripts/Source/NativeOverlays.psc). The machine-readable
[`api-v1.json`](api-v1.json) records function signatures/defaults; it is not a
separate runtime version or capability API.

## Compatibility and scope

The 2.0.0 release uses definition schema 1, settings schema 1 and material ABI3. Check the
plugin version through F4SE before any framework call, as shown in the
[integration guide](integration.md). A successful request is not GPU readiness.

The supported target is Fallout 4 1.11.240, F4SE 0.7.9 and its matching Address
Library. Other runtime/platform combinations are not certified. Text rendering,
a public C++ provider API, native equipment detection, automatic consumer
visibility rules and arbitrary effect stacks are not part of this contract.

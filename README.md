# NativeOverlays

A native F4SE framework for layered, screen-space overlays in Fallout 4.
It renders DDS artwork directly with Direct3D 11, underneath the game HUD,
without Flash or Scaleform.

Mods can combine:

- Ordered layers with independent ownership, visibility and smooth fades.
- Camera/movement inertia, named motion groups and opacity timelines.
- Normal and roughness/specular maps with authored and engine-driven lighting.
- Refractive glass, weather-driven droplets/rivulets and breathing condensation.
- Automatic replacement of supported night-vision grading behind the glass,
  without tinting near-eye artwork or the HUD.

**NativeOverlays is a framework, not a helmet mod.** It does not equip items or
choose when an overlay should be visible. A consuming mod supplies its artwork,
overlay definitions and gameplay/menu/camera policy through the Papyrus API.
Installing the framework alone does not display an overlay. Shared rain resources
are included; consumer-specific content is not.

## Documentation for mod authors

Start with the **[documentation index](docs/README.md)**:

- [Integration guide](docs/integration.md) — dependency checks, ownership and load handling.
- [Papyrus API](docs/api.md) — all public functions and compatibility rules.
- [Overlay format](docs/overlay-format.md) — JSON definitions and layer properties.
- [Materials and lighting](docs/materials.md), [glass/rain/breath](docs/effects.md),
  and [motion/animation](docs/motion.md).
- [Runtime settings](docs/settings.md) and [automatic night vision](docs/night-vision.md).

The API declaration is [`Scripts/Source/NativeOverlays.psc`](scripts/Source/NativeOverlays.psc)
in the runtime download. There is no ESP/ESL requirement from the framework.

## Licence

GPL-3.0-or-later with modding/linking exceptions; see [LICENSE](LICENSE) and
[EXCEPTIONS](EXCEPTIONS). The adapted rain shader is LGPL-2.1. Third-party
components retain their licences; the runtime includes one consolidated
`F4SE/Plugins/NativeOverlays/LICENSES.txt` with notices and release-source links.

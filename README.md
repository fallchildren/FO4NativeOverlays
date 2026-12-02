# NativeOverlays

A native F4SE framework for layered, screen-space overlays in Fallout 4.
It renders DDS artwork directly with Direct3D 11, underneath the game HUD,
without Flash or Scaleform.

Mods can combine:

- Ordered layers with independent ownership, visibility and smooth fades.
- Camera/movement inertia, named motion groups and opacity timelines.
- Normal/material maps with Fallout 4-style specular strength/smoothness,
  environment masking and separate ambient visibility, plus local height shadows
  and an optional authored reflection environment.
- Refractive glass, weather-driven droplets/rivulets and breathing condensation.
- Automatic replacement of supported night-vision grading behind the glass,
  without tinting near-eye artwork or the HUD.

**NativeOverlays is a framework, not a helmet mod.** It does not equip items or
choose when an overlay should be visible. A consuming mod supplies its artwork,
overlay definitions and gameplay/menu/camera policy through the Papyrus API.
Installing the framework alone does not display an overlay. Shared rain resources
are included; consumer-specific content is not. The optional
`F4SE/Plugins/NativeOverlays/steel-environment.dds` reflection cubemap is
supplied by a consumer and is not bundled.

## Documentation for mod authors

Start with the **[documentation index](docs/README.md)**:

- [Integration guide](docs/integration.md) — dependency checks, ownership and load handling.
- [Papyrus API](docs/api.md) — all public functions and compatibility rules.
- [Overlay format](docs/overlay-format.md) — JSON definitions and layer properties.
- [Materials and lighting](docs/materials.md), [glass/rain/breath](docs/effects.md),
  and [motion/animation](docs/motion.md).
- [Runtime settings](docs/settings.md) and [automatic night vision](docs/night-vision.md).
- [Camera view rays and optional near-eye FOV following](docs/view-projection.md),
  [directional visibility](docs/directional-visibility.md) and
  [height shadows](docs/height-shadows.md).

Version 2.0 changes material-channel semantics: material red is specular strength,
green is smoothness, blue masks environment reflection and alpha is ambient
visibility. Convert material maps authored for the 1.x roughness/metallic
interpretation before upgrading.

The API declaration is [`Scripts/Source/NativeOverlays.psc`](scripts/Source/NativeOverlays.psc)
in the runtime download. There is no ESP/ESL requirement from the framework.

## Licence

GPL-3.0-or-later with modding/linking exceptions; see [LICENSE](LICENSE) and
[EXCEPTIONS](EXCEPTIONS). The adapted rain shader is LGPL-2.1. Third-party
components retain their licences; the runtime includes one consolidated
`F4SE/Plugins/NativeOverlays/LICENSES.txt` with notices and release-source links.

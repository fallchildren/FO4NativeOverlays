# Integrating NativeOverlays

## Dependency and content layout

Require NativeOverlays 3.x, its matching F4SE and Address Library. Recommend
3.1.0 or later for the current room and outdoor sunlight response. The Windows
DLL also uses the current Microsoft Visual C++ v14 x64 runtime (the game/Proton
installation may already provide it). Import the runtime's `Scripts/Source/NativeOverlays.psc` when compiling your scripts; do not
ship another copy of the framework DLL, shader or API PEX in your mod.

Place your definitions and textures in a namespaced directory, for example:

```text
Data/NativeOverlays/ExampleMod/
    visor.json
    lens-mask.dds
    interior.dds
```

Definitions use loose filesystem paths, not direct BA2 member lookup. Texture
paths resolve relative to their JSON file. Use consistent path casing. Your mod
owns its artwork, definitions, equipment/menu/camera rules and saved gameplay
state. The framework owns only transient render instances and native effects.

## Installation and upgrading

Install the framework archive as supplied: its top-level `Data/` is merged into
the game's `Data/`, not placed inside another `Data/`. The framework has no ESP/ESL.
Keep consumer files in their own package; do not bundle another framework copy.

Use the archive's `F4SE/Plugins` and `Scripts/Source` casing. On a case-sensitive
Linux/Proton installation, do not create parallel `f4se`/`F4SE`, `plugins`/`Plugins`
or `scripts`/`Scripts` trees. With the game closed, preserve the existing complete
directories and use case-only renames if necessary before installing. If both
spellings already exist, reconcile them with your mod manager first; do not
blindly delete a tree containing other mods. Preserve any separately supplied
`nightvision_sources.txt` and intentional settings changes.

To remove the framework, disable dependent mods first, then disable its package
or remove only the files supplied by the framework archive. Do not remove shared game `Scripts` or `F4SE/Plugins` directories,
other plugins, consumer files, or a separately managed NV source list.

## Guard every entry point

`NativeOverlays.GetVersion()` cannot safely detect a missing or older plugin.
First call F4SE's `GetPluginVersion("NativeOverlays")`; absent returns -1.
For the 3.x baseline, accept packed versions **>=50331648 and <67108864**.
Use **50397184** as the lower bound if your mod requires 3.1.0 specifically.
See [version packing](api.md).

The following belongs in a player `ReferenceAlias` script or an equivalent bridge
that receives player-load events. Its `ApplyOverlayPolicy` entry point is called
by **your own** equipment/menu/camera reconciliation; it does not infer that policy.

```papyrus
Scriptname ExampleMod_OverlayBridge extends ReferenceAlias

String Owner = "ExampleMod.Visor"
Int Handle = 0

Bool Function FrameworkAvailable()
    Int version = F4SE.GetPluginVersion("NativeOverlays")
    Return version >= 50331648 && version < 67108864
EndFunction

Event OnPlayerLoadGame()
    ; Native handles are invalidated on load. Never replay a saved handle.
    Handle = 0
    ; Ask your mod to re-evaluate CURRENT equipment/camera/menu policy now.
EndEvent

Function ApplyOverlayPolicy(Bool shouldShow, Bool allowRain, Bool allowBreath)
    If !FrameworkAvailable()
        Handle = 0
        Return
    EndIf

    If Handle > 0
        If NativeOverlays.GetInstanceState(Owner, Handle) == "invalid"
            Handle = 0
        EndIf
    EndIf

    If Handle <= 0
        If !shouldShow
            Return
        EndIf
        Handle = NativeOverlays.CreateInstance(Owner, "Data/NativeOverlays/ExampleMod/visor.json")
        If Handle <= 0
            Return
        EndIf
        Debug.Trace("[ExampleMod] NativeOverlays " + NativeOverlays.GetVersion())
        ; New instances start hidden at opacity 1. Prepare the fade while hidden.
        NativeOverlays.FadeInstanceOpacity(Owner, Handle, 0.0, 0.0)
    EndIf

    NativeOverlays.SetInstanceRainEnabled(Owner, Handle, allowRain)
    NativeOverlays.SetInstanceBreathEnabled(Owner, Handle, allowBreath)
    If shouldShow
        NativeOverlays.SetInstanceVisible(Owner, Handle, true)
        NativeOverlays.FadeInstanceOpacity(Owner, Handle, 1.0, 0.2)
    Else
        ; Immediate hide for menus/cameras; retain the instance for reuse.
        NativeOverlays.SetInstanceVisible(Owner, Handle, false)
    EndIf
EndFunction

Function ReleaseOverlay()
    If FrameworkAvailable() && Handle > 0
        NativeOverlays.ReleaseInstance(Owner, Handle)
    EndIf
    Handle = 0
EndFunction
```

## Lifetime and policy

- Use a stable, unique owner key. Every instance operation needs its owner/handle.
- Recreate after load/new game, then resend current permissions, colours and
  visibility. A bare quest does not automatically receive `OnPlayerLoadGame`.
- Use equipment/menu/camera events and reconcile your desired state. Native code
  does not enforce JSON `match`/`when` metadata or provide an equipment resolver.
- Rain and breath permissions default **off**. A layer must also declare the
  corresponding capability. Do not drive animation through per-frame Papyrus calls.
- Hidden or zero-opacity instances can defer texture progress. `CreateInstance`
  succeeding does not mean the image is ready; see [resources](resources.md).
- A fade-out needs time to render. Do not immediately release or hide an instance
  whose fade you want to see. Your mod schedules later release; see [transitions](transitions.md).
- Shared motion, cache reload and profiling controls affect other consumers too.
  They are not routine per-item policy calls.

For exact failure values, state tokens and reload behaviour, use the
[API reference](api.md) and [instance reference](instances.md).

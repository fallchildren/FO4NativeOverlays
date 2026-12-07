# Stock night vision

Fallout owns the night-vision world grade. NativeOverlays observes recognized NV
and, on the validated Fallout 4 1.11.240 path, draws the visor after stock grading
and before the HUD. A visor requests this draw order with
`glass.neutralTintDuringNightVision: true`; its opted-in materials can receive
[colour bleed](night-vision-glow.md) from the graded scene.

The path is automatic; it needs no player setting or diagnostic marker. Older
boolean `nightVision` and `stockNightVisionVisor` settings are accepted for
migration but ignored. Game/mod scripts still activate NV. The renderer never
suppresses an engine contribution or runs a replacement world pass. Unknown
sources, unverified targets, and conflicting overlays retain normal drawing.
There is no NV hotkey or Papyrus activation API; RGB parameter slots are for
ordinary `scriptTint`, not NV control.

## Built-in sources

The supported exact identities include:

```text
Fallout4.esm|1e5dc3
Fallout4.esm|1d16ea
Fallout4.esm|1e5dc2
```

## Adding a mod's sources

A consumer may supply
`Data/F4SE/Plugins/NativeOverlays/nightvision_sources.txt`, one identity per line:

```text
ExampleMod.esp|001234 # local hexadecimal FormID, not a runtime load-order ID
```

- Use exact plugin filenames and local hexadecimal IDs. No wildcards, editor-name
  guesses or runtime load-order prefixes.
- Inline `#` comments are supported. File size is bounded to 8 KiB; total
  identities, including built-ins, are bounded to 64.
- A missing optional file retains built-ins. Invalid syntax disables NV hook
  installation rather than guessing. Unavailable/unsupported sources stay stock.
- The list is read at game-data-ready, not watched for changes; restart to apply.
- Additional identities belong to the mod that defines them, not the framework.
  Coordinate this shared file between consumers; do not overwrite another mod's
  list blindly. Listing an identity is not proof that every unusual grading
  configuration is supported.

Your consumer package should declare its framework version requirement and own
its additional list/content. Do not bundle another framework DLL/API/shader.

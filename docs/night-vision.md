# Automatic night vision

NativeOverlays can replace supported evaluated night-vision grading behind a
glass overlay. The full world view is graded; the near-eye artwork and game HUD
are not. Physical glass transmission/refraction remains a separate effect.

Source tint, saturation, brightness/contrast and evaluated strength/fades are
used automatically. There is no NV activation/permission Papyrus API, equipment
resolver, hotkey or name-based detection. Existing game/mod scripts still own
when their image-space effects run. Unsupported, ambiguous, stale or unreplaced
contributions are forwarded unchanged. Replacement failure restores forwarding
on the next evaluation, not retroactively.

The global `nightVision` [setting](settings.md) enables this path by default.
A framework installation with no drawable consumer overlay does not replace the
world with an empty overlay. Do not use ordinary RGB parameter slots to drive
this automatic NV path; those slots are for authored `scriptTint`.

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

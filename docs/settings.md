# Runtime settings

The runtime includes `Data/F4SE/Plugins/NativeOverlays/settings.json`:

```json
{
  "schemaVersion": 1,
  "engineLighting": true,
  "nightVision": true,
  "diagnostics": false,
  "bloodProbe": false,
  "residentBudgetMiB": 256,
  "lightingReadCache": true
}
```

Settings are read once at plugin startup. **Restart Fallout 4 after editing.**
A missing file uses these defaults; partial objects retain omitted defaults.
JSON comments are accepted. Switches must be booleans; `residentBudgetMiB` must
be an integer in 256..1024. Supplied schemaVersion must be 1, unknown keys are
rejected, and the file is limited to 16 KiB.

Invalid/unreadable settings log a warning and disable engine/NV capture and
extra diagnostics for the process. Authored lighting and original game NV remain;
budget/read-cache values fall back to their defaults, not partial invalid input.

| Setting | Meaning |
| --- | --- |
| `engineLighting` | Permit engine ambient/sun/local-light capture; instance permissions and explicit authored/script light overrides still apply. |
| `nightVision` | Permit automatic capture/replacement of supported NV contributions. Existing gameplay scripts still activate their effects; there is no NV Papyrus permission API. |
| `diagnostics` | Extra bounded NV/source/lighting/weather logs. Does not activate NV or engine lighting. Startup/resource/session events and warnings/errors still log when false. |
| `bloodProbe` | Rate-limited diagnostics for the player `TESHitEvent` blood source: event/filter counts and active mark count. Does not scan scene trees, temp-effect containers or retain engine objects. Never creates/edits engine decals or saves marks. Off by default; useful for validating the physical-hit approximation, not proof of native screen-splatter equivalence. |

| `residentBudgetMiB` | Plugin-estimated resource ceiling, default 256, maximum 1024 (1 GiB). Not reserved memory or detected total VRAM. A separate 128 MiB cache bound remains; allocation/format checks still apply. Higher headroom can restore previously denied passes and add work. |
| `lightingReadCache` | Default true. Reuse positive readable-region bounds only inside one engine-lighting capture, isolated per thread; false provides a guarded uncached A/B. No engine values/objects are cached across captures. Lock/write validation stays fresh. Cached rights do not establish lifetime; leaf read faults return false under production asynchronous SEH. |

Profiling is a separate explicit API opt-in via `SetProfilingEnabled` and
`GetProfilingStats`; it is not automatically enabled by diagnostics. Reports are
human-readable and must not be parsed as a stable machine format.

Your mod should not overwrite global settings every time it equips an item.
Use the per-instance permissions in the [API](api.md); these globals affect all
consumers. For additional supported NV identities, see [night vision](night-vision.md).

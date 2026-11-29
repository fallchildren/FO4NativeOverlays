# Runtime settings

The runtime includes `Data/F4SE/Plugins/NativeOverlays/settings.json`:

```json
{
  "schemaVersion": 1,
  "engineLighting": true,
  "nightVision": true,
  "diagnostics": false
}
```

Settings are read once at plugin startup. **Restart Fallout 4 after editing.**
A missing file uses these defaults; partial objects retain omitted defaults.
JSON comments are accepted. Values must be booleans, supplied schemaVersion must
be 1, unknown keys are rejected, and the file is limited to 16 KiB.

Invalid/unreadable settings log a warning and disable all three switches for the
process. Authored lighting and original game NV are retained.

| Setting | Meaning |
| --- | --- |
| `engineLighting` | Permit engine ambient/sun/local-light capture; instance permissions and explicit authored/script light overrides still apply. |
| `nightVision` | Permit automatic capture/replacement of supported NV contributions. Existing gameplay scripts still activate their effects; there is no NV Papyrus permission API. |
| `diagnostics` | Extra bounded NV/source/lighting/weather logs. Does not activate NV or engine lighting. Startup/resource/session events and warnings/errors still log when false. |

Profiling is a separate explicit API opt-in via `SetProfilingEnabled` and
`GetProfilingStats`; it is not automatically enabled by diagnostics. Reports are
human-readable and must not be parsed as a stable machine format.

Your mod should not overwrite global settings every time it equips an item.
Use the per-instance permissions in the [API](api.md); these globals affect all
consumers. For additional supported NV identities, see [night vision](night-vision.md).

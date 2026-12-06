# Overlay architecture (3.0)

**Status: implemented core, not the whole document.** The declarative surface below is
live in 3.0: `trigger` (camera and menu predicates, per-instance fades),
`features` (framework assets with `@default`), and the intent API
(`SetInstanceIntent`, `SetInstanceNumber`, `ClearInstanceIntent`). Everything 2.x
documents in `docs/overlay-format.md` still works unchanged, so definitions migrate
one block at a time.

**Deliberately not implemented yet**, and therefore not claimable:

* `combat:*` and `worldspace:*` predicates. Only `camera:<mode>` and `menu:<MenuName>`
  exist; any other kind is a load-time error, never a silent no-op.
* `fade.out`. Hiding is deliberately immediate — camera-specific artwork must not
  linger through a transition — so only `fade.in` currently has an effect. The key
  is parsed and validated as reserved syntax, not silently reinterpreted.
* `autoStart` is parsed and validated but does not create instances yet. Creation stays
  with the script until the ownership handover is finished.
* `worn` is a predicate over state a script must report (`SetInstanceIntent
  ("worn", …)`), because only the VM can see equipment reliably. Native does not
  re-derive equipment from events. A definition that declares `trigger.worn` starts
  **hidden** until the first report, so it cannot flash on before a script runs.
* Custom shader entry points and per-definition MCM pages are out of scope for 3.0.
* `trigger.worn` is a *declaration of intent for the mod's own script*, not a
  native query. Native consumes only the reported boolean, so the authored
  `slots`/`forms`/`keyword` are what your script should test — listing them does
  not make native check equipment.
* A definition using `trigger`, `features` or `intentKeys` will **not load on a
  2.x runtime**, because those root keys are unknown there. That is the intended
  fail-closed behaviour, but it means a definition is version-coupled: shipping
  one to a 2.x install produces a load error, not a silent downgrade.
* The Papyrus `SetInstanceIntent` family requires a **3.0.0+** runtime. The NCR
  gate accepts 2.x only because every call it makes is a 2.x call; a mod calling
  the intent natives must check `F4SE.GetPluginVersion("NativeOverlays") >= 50331648`.
* **Declared intents are stored, validated and queryable, but nothing consumes them
  visually yet.** `SetInstanceNumber("charge", …)` reaches the definition's schema
  and is range-checked; no shader parameter is driven by it. Treat the API as the
  stable surface and the visual wiring as pending, rather than assuming a value
  change is observable on screen.

Where this document and `docs/overlay-format.md` disagree, this one wins for new work.

## Per-frame cost

The menu bitset is sampled **once per frame**, not once per overlay: ten
`GetMenuOpen` lookups with interned `BSFixedString`s. The predicate itself is a few
bitwise tests, so gating several overlays costs the same as gating one.

## 1. The problem with 2.x

1. **Mechanism leaked into Papyrus.** The framework's script API does not express
   intent ("the visor should be visible"); it expresses mechanism: create the
   instance, fade to 0, enable breathing, enable rain, fade to 1, re-check every 30 s.
   Every caller re-implements policy, and every implementation differs.
2. **State is duplicated.** Native already knows camera mode, menu state and equipped
   items. Papyrus re-derives all three from VM events and then reports the answer back,
   so the two can disagree.
3. **Failure modes moved into the VM.** Missed `OnItemEquipped`, equipment changes that
   emit no event, handle invalidation after load, event bursts needing a debounce timer,
   and the "keep the instance at opacity 0 so we don't hide another owner's slot" hack
   all exist *only* because policy runs in the VM.
4. **Content is duplicated per mod.** Generic effect data (droplet normals, rivulet
   flow, condensation film, blood atlas) ships once per mod that wants it.

## 2. Ownership rule

> **Declarative** = what it looks like, and under which engine-visible conditions it may
> be shown.
> **Native** = every per-frame concern, the evaluation of those conditions, and all
> smoothing.
> **Papyrus** = only what cannot be a predicate, expressed as intent — never as
> mechanism.

| Tier | Owns |
| --- | --- |
| Definition (JSON) | appearance, materials, motion, lighting, night vision, feature enablement and asset overrides, gating, tint source, data bindings, optional custom shader entry, declared intent keys |
| Native (DLL) | frame loop, hooks, engine-state caching, trigger evaluation, fade/decay/adaptation, feature simulation, shared effect assets, shader compile + bytecode cache, budgets, profiling, user settings |
| Papyrus | `SetInstanceIntent` / `SetInstanceNumber` / `ClearInstanceIntent`, plus instance creation when `autoStart` is false. Nothing else. |
| MCM | framework settings only (global caps, performance, diagnostics). Never per-definition pages. |

**Capability ceiling.** A definition declares what exists. User preferences and script
intents may only *subtract* or *scale*. They can never create capability. Only a key
declared `mayForceShow` may override gating in the positive direction.

## 3. Definition schema

### 3.1 Root

```jsonc
{
  "name": "ncr-ranger-interior",
  "trigger": { },        // §3.2  when this overlay may be shown
  "motion": { },         // unchanged from 2.x
  "motionGroups": { },   // unchanged from 2.x
  "interiorLighting": { },
  "environmentLighting": { },
  "features": { },       // §3.3
  "bindings": { },       // §3.4
  "intentKeys": { },     // §3.5
  "shader": { },         // §3.6  optional custom entry points
  "layers": [ ],         // as in 2.x, minus per-layer feature blocks
  "projection": { }
}
```

Unknown root keys fail. Unknown layer keys remain ignored for forward compatibility, but
`make check-definitions` reports them as warnings.

### 3.2 `trigger`

```jsonc
"trigger": {
  "autoStart": true,
  "worn": { "slots": [15] },                 // or { "forms": [{ "plugin": "...", "id": "0x..." }] }
                                             // or { "keyword": "..." }; omit for non-wearable overlays
  "showWhen": ["camera:firstPerson"],
  "hideWhen": [],
  "fade": { "in": 0.2, "out": 0.2 }
}
```

* `autoStart` — the framework instantiates the overlay from the JSON alone. Default
  **false** in 3.0, flipping to true in 3.1 once the loader has proven itself.
* `worn` — evaluated from equipped items each frame. A diegetic overlay (helmet) uses it;
  a HUD overlay omits it.
* `showWhen` / `hideWhen` — predicates over a cached engine-state struct:
  `camera:firstPerson`, `camera:thirdPerson`, `menu:<MenuName>`, `combat:*`, `worldspace:*`
  (initial set: camera and menu only).
* `fade` — seconds. Native owns all timing; scripts never schedule opacity.

**Guidance:** `hideWhen` is for overlays that *replace* UI (a HUD hides on
`menu:PipboyMenu` because the Pipboy is the UI). Diegetic headwear ships
`"hideWhen": []`. Dialogue needs no rule at all — FO4 flips the camera between person
modes, and `camera:firstPerson` follows it per frame.

### 3.3 `features`

Enabling is declarative; **content is framework-owned** unless overridden.

```jsonc
"features": {
  "rain":      { "enabled": true, "strength": 1.0 },
  "breathing": { "enabled": true, "maxOpacity": 0.08 },
  "blood":     { "enabled": true, "maxOpacity": 0.7, "threshold": 0.04,
                 "flow": 0.45, "color": [0.3, 0.008, 0.01], "stamps": true },
  "nightVision": { "tone": "reference",
                   "glow": { "strength": 1.1, "radius": 0.5, "specular": 0.02 },
                   "halation": { "strength": 0.25, "radius": 0.018,
                                 "threshold": 0.2, "knee": 0.06 } }
}
```

Any asset-bearing feature accepts an override string, resolved relative to the
definition:

| Value | Meaning |
| --- | --- |
| omitted | framework default |
| `"@default"` | framework default, explicit |
| `"../my-mod/my-droplets.dds"` | mod's own asset |

Shared root:

```
Data/NativeOverlays/_framework/
├─ rain/{droplets.dds, rivulets.dds}
├─ breathing/{condensation.dds}
└─ blood/{stamps.dds, stamps-wet.dds}
```

`glass-fx/` migrates into `_framework/rain/`. Two definitions using `@default` share one
upload and one cache entry.

### 3.4 `bindings`

Dynamic values remain declarative. Each binding writes a shader slot.

```jsonc
"bindings": {
  "health": { "source": "actorValue:Health",       "range": [0, 500],  "slot": 3 },
  "rads":   { "source": "actorValue:Rads",         "range": [0, 1000], "slot": 4 },
  "ap":     { "source": "actorValue:ActionPoints", "range": [0, 200],  "slot": 5 },
  "flash":  { "source": "event:hit",               "decay": 0.4,      "slot": 6 }
}
```

Initial source set: `actorValue:*`, `omod:*`, `event:hit|damage|heal`,
`engine:time|fov|camera`, `script` (escape hatch). Values are normalised to the declared
range and clamped before upload.

### 3.5 `intentKeys`

```jsonc
"intentKeys": {
  "hidden":    { "type": "bool" },
  "hudMode":   { "type": "bool", "mayForceShow": true },
  "glowScale": { "type": "number", "range": [0, 1] }
}
```

Unknown keys are rejected at the API boundary, so a typo cannot silently do nothing.

### 3.6 `shader` (optional)

```jsonc
"shader": { "source": "shaders/ncr-hud.hlsl", "vertex": "VSMain", "pixel": "PSHud", "abi": 3 }
```

Compiled on the existing background worker into the existing bytecode cache, keyed by
source hash + profile + macros. Constraints: standard quad ABI, no extra render targets,
instruction budget checked at compile time. A definition whose shader fails to compile
leaves its layer `unready` and the rest of the overlay keeps rendering.

## 4. Per-frame evaluation

```
visible = triggerSatisfied && prefsAllow && !intent("hidden")
       || (forceShowKeySet && prefsAllow)

glow   = authoredStrength × mcmGlowCap × intent("glowScale")
blood  = authoredMaxOpacity × mcmBloodCap × intent("bloodScale")
```

Engine state (camera mode, open menus, equipped items, actor values) is read **once per
frame** into a struct and shared by every trigger and binding. No VM callbacks, no
timers, no debounce.

## 5. Papyrus surface (3.0)

```papyrus
int    Function CreateInstance(string asOwner, string asPath) global native
Bool   Function ReleaseInstance(string asOwner, int aiHandle) global native
Bool   Function SetInstanceIntent(string asOwner, int aiHandle, string asKey, bool abValue) global native
Bool   Function SetInstanceNumber(string asOwner, int aiHandle, string asKey, float afValue) global native
Bool   Function ClearInstanceIntent(string asOwner, int aiHandle, string asKey) global native
string Function DescribeInstance(string asOwner, int aiHandle) global native
```

| Parameter | Meaning |
| --- | --- |
| `asOwner` | namespace string, e.g. `"fcNCR.HelmetVisor"`. Handles are scoped to it; it also names the settings file. |
| `aiHandle` | instance handle from `CreateInstance`; `0` = none/invalid; invalidated on save load. |
| `asKey` | a key declared in `intentKeys`. |
| `abValue` / `afValue` | switch, or multiplier in the declared range. |
| returns | `false` for invalid handle/owner, unknown key, wrong type, out-of-range. Never throws, never blocks. |

Intents are **volatile**: cleared on save load and on release. A script re-publishes after
`OnPlayerLoadGame`. Writes are O(1), lock-free against the render thread (value + revision
bump only).

## 6. MCM (framework page only)

One page, `NativeOverlays`, editing framework behaviour — never a definition:

| Group | Options | Apply |
| --- | --- | --- |
| Overlays | enable all; enable in first person; enable in third person | live |
| Effects | blood; overlay night-vision lighting; breathing; rain; sway; distortion/aberration | live |
| Performance | texture quality (low/medium/high) | restart |
| Diagnostics | log verbosity; clear shader cache; write diagnostic report | live |

* Every toggle is a **cap**: `false` hides a feature even when the definition enables it;
  `true` cannot create it.
* "Night vision" here means our added lighting/halo only — the game's NV image is
  untouched.
* Persisted to `Data/MCM/Config/NativeOverlays/settings.ini`; native owns defaults and
  validation, MCM owns presentation. MCM is an **optional** dependency — without it the
  framework runs on defaults.

## 7. Removals (3.0 is breaking; no deprecation period)

| Removed | Replaced by |
| --- | --- |
| `SetInstanceVisible` | `trigger` |
| `FadeInstanceOpacity` | `trigger.fade` |
| `SetInstanceBreathEnabled` | `features.breathing.enabled` |
| `SetInstanceRainEnabled` | `features.rain.enabled` |
| `SetInstanceRainExposure` | framework auto-exposure (already native) |
| `SetInstanceParam` (slots 0–2 tint) | `tint` block |
| `SetInstanceAutoLighting` | `features` / `environmentLighting` |
| per-layer `breath`, `blood`, `glass`, `nightVisionGlow`, `nightVisionHalation` blocks | `features` |
| `glass-fx/` root | `_framework/rain/` |

Nothing outside this repository uses the 2.x script API (NCR is the only consumer), so
removal is a clean cut rather than a compatibility layer.

## 8. Migration of NCR

1. Definition: move per-layer feature blocks to `features`; add `trigger` with
   `autoStart: true`, `worn.slots: [15]`, `showWhen: ["camera:firstPerson"]`,
   `hideWhen: []`, `fade { in: 0.2, out: 0.2 }`; replace tint with the plugin-qualified
   OMOD map; point blood/breath/rain assets at `@default` or keep overrides.
2. Script: keep `CreateInstance` only for `OnPlayerLoadGame`; delete equipment scanning,
   menu list, refresh coalescing, timers, fades and feature toggles.
3. Delete now-unused duplicate assets.

## 9. Testing

* **Host tests** (no game): trigger predicate evaluation over a synthetic state struct;
  binding normalisation/clamping; schema validation and defaults; intent validation
  (unknown key, wrong type, range); settings store round-trip; precedence/cap arithmetic.
* **Schema drift guard**: a test asserting every key the parser accepts appears in
  `docs/examples/complete.json`, so the reference example cannot rot.
* **Definition examples** (`docs/examples/`): `minimal.json` (≈10 lines, autoStart, one
  layer), `helmet.json` (NCR-shaped), `complete.json` (every accepted key, commented).
* **GPU tests**: existing D3D harnesses continue to cover materials, NV, halation, blood
  and the quad ABI.
* **In-game**: only after the above pass — gating in all camera/dialogue states, feature
  toggles live, sway at 0, intent veto, save/load handle invalidation.

## 10. Non-goals

* Per-definition MCM pages.
* Script-visible rendering mechanism (opacity, timing, layer lists).
* Reading engine state on the render thread without the existing guarded paths.
* Changing the approved look: 3.0 is an architecture change, not an art change.

## 11. Implementation order

1. `Trigger` evaluator + `EngineState` cache (host-testable, no game).
2. `bindings` + normalisation and slot upload.
3. Schema migration: `features`, `trigger`, `tint`, `intentKeys`; remove per-layer blocks.
4. Shared `_framework/` assets and `@default` resolution.
5. Intent API + `autoStart`/`ReleaseInstance`.
6. Settings store + MCM page.
7. Custom shader entry + compile-time constraints.
8. Delete the 2.x script surface and migrate NCR.

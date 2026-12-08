# Triggers and intents

NativeOverlays 3.1.0 can evaluate camera and menu rules from an overlay definition.
The consuming mod still creates instances, chooses equipment, and recreates handles
after load. For exact fields and supported predicates see the [overlay format](overlay-format.md#trigger).

## Ownership

| Component | Responsibility |
| --- | --- |
| Definition | Layer order and art, materials, feature limits, and native visibility rules. |
| Framework | Draw order, camera/menu checks, transition smoothing, and resource preparation. |
| Consumer script | Equipment checks, reporting intent, instance lifetime, and explicit visibility or effect permissions. |

A native trigger restricts an instance the script has already made visible; it
does not replace `CreateInstance` or `SetInstanceVisible`. Without a `trigger`,
use the [`when` camera fields](overlay-format.md#when) and handle menu policy in
Papyrus. Hiding at the native boundary does not unload the overlay.

## Reporting intent

[`SetInstanceIntent`](api.md#declarative-intents-3) can report the built-in keys
`hidden` and `worn` for definitions with a `trigger`. `hidden=true` vetoes the
draw; clearing it does not force the overlay past another visibility rule.
If you list `worn.slots`, report `worn=true` after checking the relevant item to
open the equipment gate. The framework does not inspect the slot list, form list
or keyword itself. A forms- or keyword-only declaration does not start with the
same closed gate, so set the intended policy before showing the instance.

Declared `intentKeys` let a script report Boolean or numeric values. The native
API validates keys, types and ranges, but custom values do not drive shader
parameters in the current release. Intent values are session-local; re-report
current policy after loading rather than replaying a saved handle.

## Shared features

[`features`](overlay-format.md#features) adjusts layers that already implement a
feature. It does not generate new layers, replace authored art unless requested,
or grant permissions that a consumer must set explicitly. The runtime package
provides `@default` rain maps, not default breath film or blood atlases.

`trigger.autoStart` and `trigger.fade.out` are reserved syntax. They do not create
instances or delay hiding. The release does not provide custom shader entry
points or native equipment resolution.

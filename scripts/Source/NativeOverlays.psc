; NativeOverlays: owned-instance public contract (31 functions).
; Requires F4SE. Before ANY call here, check F4SE.GetPluginVersion("NativeOverlays"):
; supported 3.x range is >= 50331648 and < 67108864. For 3.1.0 use >= 50397184.
; See docs/api.md and docs/integration.md.
; Papyrus owns equipment/menu/camera policy. No automatic-NV scripting API.
Scriptname NativeOverlays Native Hidden

; Human-readable build version, from the same VERSION used by plugin metadata.
; Not a readiness query; do not compare version strings lexicographically.
string Function GetVersion() global native

; Owner: namespaced, case-sensitive key (1..128 bytes), not a security boundary.
; Max 16 owned instances. Positive session-local handles start hidden at opacity 1.
; Zero means failure; recreate after load. Wrong-owner/stale mutations return false.
; Initial definition read/parse is bounded and synchronous; textures load later.
int Function CreateInstance(string asOwner, string asPath) global native
bool Function ReleaseInstance(string asOwner, int aiHandle) global native
bool Function SetInstanceVisible(string asOwner, int aiHandle, bool abVisible) global native
; Real-time 0..1 opacity; nonpositive duration snaps. Same target does not restart.
; Does not release or change visibility. Fade out before releasing if desired.
bool Function FadeInstanceOpacity(string asOwner, int aiHandle, float afTarget, float afSeconds) global native

; Declarative gating (3.0). The definition decides what is allowed; scripts only
; report state. An undeclared key, a wrong type or an out-of-range value returns
; false and changes nothing, so a typo can never silently pass.
; Keys "hidden" and "worn" are built in and never need declaring.
; "hidden" is a veto: it can hide an overlay, never force one visible.
; Intents are volatile: cleared on load and on release.
bool Function SetInstanceIntent(string asOwner, int aiHandle, string asKey, bool abValue) global native
bool Function SetInstanceNumber(string asOwner, int aiHandle, string asKey, float afValue) global native
bool Function ClearInstanceIntent(string asOwner, int aiHandle, string asKey) global native

; Both permissions default off. Breath needs a breath-eligible layer; disabling
; stops production and lets film dissipate. Rain uses native weather/cover input.
; Exposure 0..1 is an additional script shelter override; water dries naturally.
bool Function SetInstanceBreathEnabled(string asOwner, int aiHandle, bool abEnabled) global native
bool Function SetInstanceRainEnabled(string asOwner, int aiHandle, bool abEnabled) global native
bool Function SetInstanceRainExposure(string asOwner, int aiHandle, float afExposure) global native

; Smoothed linear RGB 0..4; slot 0=key, 1=fill. Zero switches that light off.
; Explicit powered-key overrides take priority over automatic engine lighting.
bool Function SetInstanceLightColor(string asOwner, int aiHandle, int aiSlot, float afRed, float afGreen, float afBlue) global native
bool Function SetInstanceInteriorAmbient(string asOwner, int aiHandle, float afRed, float afGreen, float afBlue) global native
; Requires configured rawDark/rawBright calibration when enabling. See settings
; and lighting docs for actor ambient gain versus engine-lighting permissions.
bool Function SetInstanceAutoLighting(string asOwner, int aiHandle, bool abEnabled) global native
; Finite shader parameter, slots 0..3. For scriptTint, slots 0..2 supply RGB.
bool Function SetInstanceParam(string asOwner, int aiHandle, int aiSlot, float afValue) global native
bool Function RestartInstanceTimeline(string asOwner, int aiHandle, int aiLayer) global native

; Lower order draws first; ties use creation order. Default 0. Invalid getter
; also returns 0; use GetInstanceState to distinguish invalid from default.
bool Function SetInstanceOrder(string asOwner, int aiHandle, int aiOrder) global native
int Function GetInstanceOrder(string asOwner, int aiHandle) global native
; loading, ready, partial, failed, invalid. Visibility-independent resource state;
; hidden/zero-opacity instances can defer loading. Ready does not mean visible.
string Function GetInstanceState(string asOwner, int aiHandle) global native

; Queues CPU parsing and atomic GPU preparation: true means accepted, not committed.
; Empty path retries latest request. Last-ready art/live state survive failure.
bool Function ReloadInstance(string asOwner, int aiHandle, string asPath = "") global native
; Current definition versus latest requested path (which may have failed).
; Empty strings for invalid handles. Current path is lexically normalized;
; pending/failed requested path may retain the caller's spelling.
string Function GetInstancePath(string asOwner, int aiHandle) global native
string Function GetInstanceRequestedPath(string asOwner, int aiHandle) global native
; idle, parsing, preparing, failed, invalid. Separate from current resource state.
string Function GetInstanceReloadState(string asOwner, int aiHandle) global native
; Human-readable diagnostics, not machine-readable error/report formats.
string Function GetInstanceLastError(string asOwner, int aiHandle) global native
string Function DescribeInstance(string asOwner, int aiHandle) global native

; SHARED comfort controls: affect all owners, not just the calling mod.
; Intensity 0..1 scales translation/roll; zero resets history but keeps art visible.
bool Function SetMotionIntensity(float afIntensity) global native
float Function GetMotionIntensity() global native
; Clear shared motion history, e.g. after a scripted teleport.
bool Function ResetMotion() global native

; GLOBAL author/debug operation: invalidate texture cache and queue reload on
; drawable frames. Does not reparse JSON/change visibility; no completion guarantee.
bool Function ReloadTextures() global native
; GLOBAL opt-in, nonblocking CPU/GPU profiling. True starts a fresh capture;
; false stops and retains results. Stats are human-readable, not a stable format.
bool Function SetProfilingEnabled(bool abEnabled) global native
string Function GetProfilingStats() global native

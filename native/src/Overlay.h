// Overlay definition: the data model for a single overlay.
//
// Mirrors the JSON described in the design doc. Kept free of game and D3D types
// so it can be parsed and tested on the host.

#pragma once

#include <string>
#include <vector>
#include <map>
#include "Timeline.h"
#include "Lighting.h"
#include "EnvironmentLight.h"
#include "DirectionalVisibility.h"
#include "NightVisionGlow.h"
#include "Trigger.h"

namespace ovl
{
	inline constexpr std::size_t kMaxDefinitionBytes=1024*1024, kMaxDefinitionLayers=32;
	enum class Anchor
	{
		Fill,      // stretch to the whole screen (most overlays)
		Fit,       // preserve aspect, letterboxed inside the screen
		Cover,     // preserve aspect, centred crop covering the screen
		BottomLeft,
		BottomRight,
		TopLeft,
		TopRight,
		Center
	};

	enum class Blend
	{
		Normal,    // straight alpha blend
		Additive   // good for glows and readouts
	};

	struct Glass
	{
		bool enabled{};
		float tintStrength{.22f}, rainStrength{1}, refractionPixels{3};
		bool neutralTintDuringNightVision{};
		// Authored Toadstorm data maps (linear RGBA): droplet R/G normal, B
		// erosion phase, A height; rivulet R/G normal, B/A flow. Kept separate
		// from material-map semantics so ordinary lighting layers stay unaffected.
		std::string dropletsMap, rivuletsMap;
	};

	// Engine-driven blood: the layer's opacity follows the game's own blood
	// state (screen splatter, weapon blood, body decals) instead of a timer, so
	// artwork appears and clears when the engine's decals do. Authored artwork
	// only; the engine's decal placement is never copied.
	struct BloodOverlay
	{
		bool enabled{};
		float maxOpacity{.75f};   // ceiling applied to the detected level
		float threshold{.03f};   // levels at or below this draw nothing
		// Thin viscous runnels animating the layer's own coverage. Speed is a
		// multiplier on the authored creep rate; 0 keeps the splash static.
		bool flow{};
		bool varyPlacement{}; // opt-in stable layout per wet episode, not per hit
		bool impactStamps{}; // bounded player-hit marks, 2x2 atlas of 256x384 cells
		float flowSpeed{1.0f};
		std::array<float,3> color{.34f,.035f,.03f}; // encoded blood-flow colour
		// Toadstorm-compatible data: R,G normals; B,A flow vector controls.
		// Linear data, never colour, and bound to the otherwise unused t3 slot for
		// ordinary artwork layers.
		std::string flowMap;
		std::string flowMask; // linear R: authored soft downstream wet region (t1)
	};

	struct Layer
	{
		std::string texture;
		std::string normalMap; // linear XY normals, positive Z reconstructed, +Y up
		std::string materialMap; // linear R specular strength, G smoothness, B env mask, A ambient visibility
		DirectionalVisibility directionalVisibility; // optional tagged material atlas, not ambient AO
		NightVisionGlow nightVisionGlow; // opt-in near-eye NV illumination, never grading
		NightVisionHalation nightVisionHalation; // glass owner: highlight halo after artwork, before HUD
		BloodOverlay blood; // opacity follows the engine's own blood state
		float minimumAmbient{}; // optional artistic readability floor, linear 0..0.1
		float normalStrength{ 1.0f };
		float roughness{ 0.7f };
		bool breath{ false }; // eligibility, independent of per-instance permission
		float breathMaxOpacity{ 0.12f };
		Timeline opacityTimeline;
		Glass glass; // aperture-mask layer: tint + optional rain refraction
		std::string motionGroup; // empty uses the overlay's default motion
		Anchor anchor{ Anchor::Fill };
		float depth{ 1.0f };        // parallax multiplier; zero stays fixed
		Blend blend{ Blend::Normal };
		float opacity{ 1.0f };
		bool lighting{ false };    // opt in to linear ambient-light modulation
		bool sceneVisibility{ false }; // opt-in bounded scene-aware ordinary artwork
		float sceneMinimumCoverage{ .25f }; // before contrast limiting; not final alpha floor
		float sceneShadowAttenuation{}; // maximum additional attenuation in deep shadows
		bool scriptTint{ false }; // Multiply RGB by Papyrus params 0..2.
		bool oversized{ true };     // pad so motion never exposes an edge
	};

	// Rain maps share runtime normal/material SRV slots with ordinary surfaces.
	// Never infer structural occlusion from those slots: the source glass would
	// otherwise mask its own opening immediately after we extract through it.
	inline bool OccludesNightVisionSource(const Layer& layer) noexcept
	{
		return !layer.glass.enabled && !layer.normalMap.empty() && layer.blend==Blend::Normal;
	}

	struct Motion
	{
		bool operator==(const Motion&) const = default;
		float locomotionGain{ 0.0f }; // opt-in velocity-driven gait/strafe response
		float accelerationGain{ 0.0f }; // 0..1, additional bounded directional response
		float landingGain{ 0.0f };      // 0..1, additional bounded landing compression
		float MovementBound() const noexcept
		{ return locomotionGain * (1.0f + .35f * accelerationGain + .65f * landingGain); }
		float rollGain{ 0.0f };     // radians per radian/second; opt-in
		float maxRoll{ 0.01f };     // radians, before depth scaling
		float gain{ 0.004f };       // screen fraction per radian/second
		float maxOffset{ 0.015f };  // screen fraction, before depth scaling
		float turnLag{ 0.04f };     // spring smooth time for look motion
		float sprintBob{ 0.3f };
		float hitKick{ 0.5f };
		float fireKick{ 0.4f };
	};

	struct Match
	{
		std::string keyword;        // e.g. "ArmorBodyPartEyes"
		std::string form;           // e.g. "Mod.esp|0x800"; empty = keyword only
		std::string modelPath;      // legacy: matches the armour model path
	};

	struct When
	{
		bool firstPerson{ true };
		bool thirdPerson{ false };
		std::vector<std::string> hideIn;   // menu names, e.g. "pipboy"

		// Declarative gating (3.0). When `hasTrigger` is set the trigger replaces
		// the legacy firstPerson/thirdPerson pair and is evaluated every frame
		// against engine state; the script API can only veto or scale it.
		bool hasTrigger{};
		Trigger trigger;

		// Equipped-item predicate. Empty means "no wearable", which is what a HUD
		// overlay wants; a helmet declares its slot or form.
		std::vector<unsigned> wornSlots;
		std::vector<std::string> wornForms;   // "Plugin.esp|0x00081A"
		std::string wornKeyword;
	};

	// Feature enablement and content overrides. Content is framework-owned unless
	// a definition overrides the path; "@default" asks for the framework copy.
	struct Features
	{
		bool declared{};   // false: no `features` block, leave per-layer blocks alone
		bool rain{}, breathing{}, blood{}, nightVision{};
		float rainStrength{ 1.0f };
		float breathMaxOpacity{ 0.12f };
		std::string rainDroplets, rainRivulets;   // empty = framework default
		std::string breathFilm;
		std::string bloodStamps, bloodWet;
	};

	// Framework-owned defaults. A definition asks for these with "@default" and
	// receives the framework's current artwork on every load, including after a
	// framework update, without copying files into its own folder.
	inline constexpr const char* kDefaultRainDroplets = "Data/NativeOverlays/_framework/rain/droplets.dds";
	inline constexpr const char* kDefaultRainRivulets = "Data/NativeOverlays/_framework/rain/rivulets.dds";
	inline constexpr const char* kDefaultBreathFilm = "Data/NativeOverlays/_framework/breathing/film.dds";
	inline constexpr const char* kDefaultBloodStamps = "Data/NativeOverlays/_framework/blood/stamps.dds";
	inline constexpr const char* kDefaultBloodWet = "Data/NativeOverlays/_framework/blood/wet.dds";

	// Empty and the "@default" marker both mean "framework artwork".
	inline std::string FrameworkAsset(const std::string& requested, const char* fallback)
	{
		return requested.empty() || requested == "@default" ? std::string(fallback) : requested;
	}

	struct OverlayDefinition
	{
		int schemaVersion{1};
		bool referenceNightVisionTone{}; // nightVisionTone: legacy (default) or reference
		std::string name;
		Match match;
		When when;
		Features features;
		std::map<std::string, IntentKey> intentKeys;
		std::vector<Layer> layers;
		Motion motion;
		InteriorLighting interiorLighting;
		EnvironmentLightConfig environmentLighting;
		float referenceHorizontalFov{}; // 0: screen locked; explicit 20..160 degree near-eye reference
		std::map<std::string, Motion> motionGroups;
		std::vector<std::string> effects;

		// Filled in by the loader, not the JSON.
		std::string sourcePath;

		// A definition is only usable if it has at least one layer to draw.
		bool IsValid() const noexcept { return !layers.empty(); }
	};

	// Parses one overlay definition. `error` receives "<line>: <message>" on
	// failure. File reads and relative-path resolution are in DefinitionIO.h.
	bool ParseOverlay(const std::string& text, OverlayDefinition& out, std::string& error);

	// Maps the JSON spellings to enums. Exposed for tests and for the error
	// messages, which need to name the bad value.
	bool ParseAnchor(const std::string& text, Anchor& out) noexcept;
	bool ParseBlend(const std::string& text, Blend& out) noexcept;
}

// Declarative visibility gating, evaluated natively every frame.
//
// A definition says when an overlay *may* be shown; the engine state supplies the
// answer. Nothing here touches Papyrus, timing or rendering, so the whole decision
// is testable without the game.
//
// Ownership rule: a script may veto or scale, never create capability. That is why
// the positive direction is limited to `showWhen`/`hideWhen` authored in the JSON.

#pragma once
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ovl
{
	// Engine menus a definition may reference. Kept small and explicit so an
	// unknown name is an authoring error rather than a silent no-op.
	inline constexpr std::array<std::string_view, 10> kMenuNames{
		"PipboyMenu", "ScopeMenu", "TerminalMenu", "DialogueMenu", "WorkshopMenu",
		"ExamineMenu", "ContainerMenu", "LockpickingMenu", "HackingMenu", "LooksMenu" };

	// 0 = not a known menu name.
	constexpr unsigned MenuBit(std::string_view name)
	{
		for (std::size_t i = 0; i < kMenuNames.size(); ++i)
			if (kMenuNames[i] == name)
				return 1u << i;
		return 0;
	}

	constexpr unsigned kAnyCamera{ 0b11 };   // bit 0 first person, bit 1 third person

	// Everything the evaluator needs, refreshed once per frame by the renderer.
	struct EngineState
	{
		bool firstPerson{ true };
		bool wornSatisfied{ true };      // equipped-item predicate, computed natively
		unsigned openMenus{};            // bitset of MenuBit()
	};

	struct Trigger
	{
		bool autoStart{};

		// Bit 0 first person, bit 1 third person. Both set = "any camera", which is
		// what a HUD wants; a diegetic helmet sets only bit 0.
		unsigned showCamera{ kAnyCamera };
		unsigned hideCamera{};
		unsigned requiredMenus{};        // all must be open (rare, but explicit)
		unsigned hiddenMenus{};          // any open menu hides

		float fadeIn{ 0.0f };
		float fadeOut{ 0.0f };

		// True when `wornSatisfied` is meaningful at all. A HUD overlay has no
		// wearable, so the state flag is ignored instead of silently requiring one.
		bool usesWorn{};

		[[nodiscard]] bool AllowsCamera(bool firstPerson) const
		{
			const unsigned bit = firstPerson ? 1u : 2u;
			return (showCamera & bit) != 0 && (hideCamera & bit) == 0;
		}

		[[nodiscard]] bool Evaluate(const EngineState &state) const
		{
			if (usesWorn && !state.wornSatisfied)
				return false;
			if (!AllowsCamera(state.firstPerson))
				return false;
			if (hiddenMenus & state.openMenus)
				return false;
			if (requiredMenus && (state.openMenus & requiredMenus) != requiredMenus)
				return false;
			return true;
		}
	};

	// Fade duration for a transition, from the authored trigger. Split out so the
	// evaluator stays free of timing concerns.
	constexpr float FadeSeconds(const Trigger &trigger, bool becomingVisible)
	{
		return becomingVisible ? trigger.fadeIn : trigger.fadeOut;
	}

	// Declared script-intent keys. The definition is the schema: an undeclared key
	// is rejected at the API boundary instead of silently doing nothing.
	struct IntentKey
	{
		enum class Type
		{
			Boolean,
			Number
		};
		Type type{ Type::Boolean };
		float minimum{ 0.0f }, maximum{ 1.0f };
		// No "force show" flag: a script may veto or scale, never create capability.
	};

	// Compiled predicate lists from `trigger.showWhen` / `trigger.hideWhen`.
	// Pure string work so the schema can be tested without the game.
	inline Trigger CompileTrigger(const std::vector<std::string> &showWhen,
		const std::vector<std::string> &hideWhen, std::string &error)
	{
		error.clear();
		Trigger out;
		// Start closed: the default kAnyCamera would make a single camera term
		// indistinguishable from "any camera" because the mask only ever grows.
		out.showCamera = 0;
		bool cameraInShow{};

		auto cameraBit = [](std::string_view mode) -> unsigned {
			if (mode == "firstPerson")
				return 1u;
			if (mode == "thirdPerson")
				return 2u;
			return 0u;
		};

		for (const auto &entry : showWhen) {
			const auto colon = entry.find(':');
			if (colon == std::string::npos) {
				error = "trigger.showWhen entry '" + entry + "' must be '<kind>:<value>'";
				return out;
			}
			const std::string_view kind{ entry.data(), colon };
			const std::string_view value{ entry.data() + colon + 1, entry.size() - colon - 1 };
			if (kind == "camera") {
				const unsigned bit = cameraBit(value);
				if (!bit) {
					error = "trigger.showWhen camera mode '" + std::string{ value } +
						"' must be firstPerson or thirdPerson";
					return out;
				}
				out.showCamera |= bit;
				cameraInShow = true;
			}
			else if (kind == "menu") {
				const unsigned bit = MenuBit(value);
				if (!bit) {
					error = "trigger.showWhen menu '" + std::string{ value } + "' is not a known menu";
					return out;
				}
				out.requiredMenus |= bit;
			}
			else {
				error = "trigger.showWhen kind '" + std::string{ kind } + "' is not supported";
				return out;
			}
		}
		// No camera entry means "any camera": the cheap path for a HUD.
		if (!cameraInShow)
			out.showCamera = kAnyCamera;

		for (const auto &entry : hideWhen) {
			const auto colon = entry.find(':');
			if (colon == std::string::npos) {
				error = "trigger.hideWhen entry '" + entry + "' must be '<kind>:<value>'";
				return out;
			}
			const std::string_view kind{ entry.data(), colon };
			const std::string_view value{ entry.data() + colon + 1, entry.size() - colon - 1 };
			if (kind == "camera") {
				const unsigned bit = cameraBit(value);
				if (!bit) {
					error = "trigger.hideWhen camera mode '" + std::string{ value } +
						"' must be firstPerson or thirdPerson";
					return out;
				}
				out.hideCamera |= bit;
			}
			else if (kind == "menu") {
				const unsigned bit = MenuBit(value);
				if (!bit) {
					error = "trigger.hideWhen menu '" + std::string{ value } + "' is not a known menu";
					return out;
				}
				out.hiddenMenus |= bit;
			}
			else {
				error = "trigger.hideWhen kind '" + std::string{ kind } + "' is not supported";
				return out;
			}
		}
		return out;
	}
}

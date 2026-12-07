// Declarative gating (3.0): predicate compilation, parse validation, intent keys
// and the features-to-layer folding. Pure host logic, no engine or GPU.
#include "../native/src/Json.h"
#include "../native/src/Overlay.h"
#include "../native/src/Trigger.h"

#include <cmath>
#include <fstream>
#include <iterator>
#include <iostream>
#include <stdexcept>
#include <string>

namespace
{
	int failures = 0;

	void Check(bool condition, const std::string &what)
	{
		std::cout << (condition ? "PASS " : "FAIL ") << what << '\n';
		if (!condition)
			++failures;
	}

	const char *kLayer = R"("layers": [{"texture": "a.dds", "glass": {"rainStrength": 1}}])";

	ovl::OverlayDefinition Parse(const std::string &text)
	{
		ovl::OverlayDefinition definition;
		std::string error;
		if (!ovl::ParseOverlay(text, definition, error))
			throw std::runtime_error("fixture must parse: " + error);
		return definition;
	}

	void MustFail(const std::string &text, const std::string &expectedFragment)
	{
		ovl::OverlayDefinition definition;
		std::string error;
		const bool parsed = ovl::ParseOverlay(text, definition, error);
		Check(!parsed && error.find(expectedFragment) != std::string::npos,
			"rejects " + expectedFragment + (parsed ? " (parsed!)" : ""));
	}
}

// Optional CLI: validate a real definition file with the shipping parser, so a
// migration can be checked before it reaches the game.
//   ./test_trigger --definition path/to/overlay.json
int main(int argc, char **argv)
{
	try
	{
		for (int n = 1; n + 1 < argc; ++n) {
			if (std::string(argv[n]) != "--definition")
				continue;
			std::ifstream file(argv[n + 1], std::ios::binary);
			if (!file) {
				std::cout << "FAIL definition file missing: " << argv[n + 1] << '\n';
				return 1;
			}
			const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			ovl::OverlayDefinition definition;
			std::string error;
			if (!ovl::ParseOverlay(text, definition, error)) {
				std::cout << "FAIL definition rejected: " << error << '\n';
				return 1;
			}
			std::cout << "PASS definition accepted: " << argv[n + 1] << " (" << definition.layers.size() << " layers)\n";
		}
		// Legacy definitions keep the 2.x policy exactly: no trigger, no features.
		{
			auto d = Parse(R"({"layers": [{"texture": "a.dds"}]})");
			Check(!d.when.hasTrigger && d.when.firstPerson && !d.when.thirdPerson,
				"legacy default stays first-person-only");
		}

		// A HUD asks for no camera, so it receives every camera.
		{
			auto d = Parse(std::string(R"({"trigger": {"showWhen": []}, )") + kLayer + "}");
			Check(d.when.hasTrigger && d.when.trigger.showCamera == ovl::kAnyCamera,
				"empty showWhen means any camera");
		}

		// Diegetic helmet: first person only, hidden while the Pipboy is open.
		{
			auto d = Parse(std::string(R"({"trigger": {"showWhen": ["camera:firstPerson"], "hideWhen": ["menu:PipboyMenu"], "fade": {"in": 0.2, "out": 0.2}, "worn": {"slots": [32, 33]}}, )") + kLayer + "}");
			ovl::EngineState s{};
			s.firstPerson = true;
			s.wornSatisfied = true;
			Check(d.when.trigger.Evaluate(s), "helmet shows in first person while worn");
			s.openMenus = ovl::MenuBit("PipboyMenu");
			Check(!d.when.trigger.Evaluate(s), "helmet hides while the Pipboy is open");
			s.openMenus = 0;
			s.wornSatisfied = false;
			Check(!d.when.trigger.Evaluate(s), "helmet hides when not worn");
			s.wornSatisfied = true;
			s.firstPerson = false;
			Check(!d.when.trigger.Evaluate(s), "helmet hides in third person");
			Check(ovl::FadeSeconds(d.when.trigger, true) == 0.2f, "authored fade-in is used");
		}

		// An overlay with no wearable ignores equipment state entirely.
		{
			auto d = Parse(std::string(R"({"trigger": {"showWhen": []}, )") + kLayer + "}");
			ovl::EngineState s{};
			s.wornSatisfied = false;
			Check(d.when.trigger.Evaluate(s), "unwearable overlay ignores worn state");
		}

		// Validation must fail closed with a usable message.
		MustFail(std::string(R"({"trigger": {"showWhen": ["camera:roof"]}, )") + kLayer + "}", "must be firstPerson or thirdPerson");
		MustFail(std::string(R"({"trigger": {"hideWhen": ["menu:Nope"]}, )") + kLayer + "}", "is not a known menu");
		MustFail(std::string(R"({"trigger": {"showWhen": ["firstPerson"]}, )") + kLayer + "}", "must be '<kind>:<value>'");
		MustFail(std::string(R"({"trigger": {"showWhen": ["body:head"]}, )") + kLayer + "}", "is not supported");
		MustFail(std::string(R"({"trigger": {"fade": {"in": 9}}, )") + kLayer + "}", "trigger.fade");
		MustFail(std::string(R"({"trigger": {"autoStart": "yes"}, )") + kLayer + "}", "autoStart must be boolean");
		MustFail(std::string(R"({"trigger": {"worn": {"slots": [64]}}, )") + kLayer + "}", "trigger.worn.slots");
		MustFail(std::string(R"({"trigger": {"worn": {}}, )") + kLayer + "}", "requires slots, forms or keyword");
		MustFail(std::string(R"({"trigger": [], )") + kLayer + "}", "trigger must be an object");
		// Unknown keys in nested blocks are authoring errors, not silent no-ops.
		MustFail(std::string(R"({"trigger": {"showWhens": []}, )") + kLayer + "}", "trigger has unknown field");
		MustFail(std::string(R"({"trigger": {"fade": {"in": 1, "when": 2}}, )") + kLayer + "}", "trigger.fade has unknown field");
		MustFail(std::string(R"({"trigger": {"worn": {"slot": [32]}}, )") + kLayer + "}", "trigger.worn has unknown field");
		// Built-in intent keys cannot be shadowed, and unknown declarations fail.
		MustFail(std::string(R"({"intentKeys": {"hidden": {"type": "bool"}}, )") + kLayer + "}", "is a built-in key");
		MustFail(std::string(R"({"intentKeys": {"charge": {"type": "number", "default": 1}}, )") + kLayer + "}", "intentKeys.charge has unknown field");

		// features is framework policy folded into the layers that implement it.
		{
			auto d = Parse(std::string(R"({"features": {"rain": {"enabled": false}, "blood": {"enabled": false}}, )") + kLayer + "}");
			Check(d.features.declared && !d.features.rain, "features block parsed");
			Check(d.layers[0].glass.rainStrength == 0.0f, "disabled rain clears the glass rain strength");
		}
		{
			auto d = Parse(std::string(R"({"features": {"rain": {"enabled": true, "strength": 0.5}}, )") + kLayer + "}");
			Check(std::fabs(d.layers[0].glass.rainStrength - 0.5f) < 1e-6f, "feature strength scales the layer strength");
			Check(d.layers[0].glass.dropletsMap == ovl::kDefaultRainDroplets, "omitted droplets resolve to framework artwork");
			Check(d.layers[0].glass.rivuletsMap == ovl::kDefaultRainRivulets, "omitted rivulets resolve to framework artwork");
		}
		{
			auto d = Parse(std::string(R"({"features": {"rain": {"droplets": "@default", "rivulets": "mine/wet.dds"}}, )") + kLayer + "}");
			Check(d.layers[0].glass.dropletsMap == ovl::kDefaultRainDroplets, "@default marker maps to framework artwork");
			Check(d.layers[0].glass.rivuletsMap == "mine/wet.dds", "explicit override is preserved verbatim");
		}
		// Adding a features block must not replace art the layer already names.
		{
			auto d = Parse(R"({"features": {"rain": {"enabled": true}}, "layers": [{"texture": "a.dds", "glass": {"rainStrength": 1, "dropletsMap": "mine/drops.dds", "rivuletsMap": "mine/wet.dds"}}]})");
			Check(d.layers[0].glass.dropletsMap == "mine/drops.dds" && d.layers[0].glass.rivuletsMap == "mine/wet.dds",
				"omitted feature paths keep the layer's authored rain art");
		}
		{
			auto d = Parse(R"({"features": {"blood": {"enabled": true}}, "layers": [{"texture": "mine/blood.dds", "blood": {"flow": true, "flowMask": "mine/wet.dds"}}]})");
			Check(d.layers[0].texture == "mine/blood.dds" && d.layers[0].blood.flowMask == "mine/wet.dds",
				"omitted blood stamps keep the layer's authored atlas and mask");
		}
		MustFail(std::string(R"({"features": {"rain": {"strength": 9}}, )") + kLayer + "}", "features.rain.strength");
		MustFail(std::string(R"({"features": {"blood": []}, )") + kLayer + "}", "features");
		// A typo in a glass key must fail loudly instead of rendering other art.
		MustFail(std::string(R"({"layers": [{"texture": "a.dds", "glass": {"droplets": "x.dds"}}]})"), "unknown glass field");
		MustFail(std::string(R"({"layers": [{"texture": "a.dds", "glass": {"rainStrength": 1, "drops": 2}}]})"), "unknown glass field");

		// Intent keys are the schema for script writes, so they carry type and range.
		{
			auto d = Parse(std::string(R"({"intentKeys": {"scope": {"type": "bool"}, "charge": {"type": "number", "range": [0, 2]}}, )") + kLayer + "}");
			Check(d.intentKeys.size() == 2 && d.intentKeys["scope"].type == ovl::IntentKey::Type::Boolean,
				"declared boolean intent");
			Check(d.intentKeys["charge"].maximum == 2.0f, "declared numeric intent keeps its range");
		}
		MustFail(std::string(R"({"intentKeys": {"score": {"type": "text"}}, )") + kLayer + "}", "type must be bool or number");
		MustFail(std::string(R"({"intentKeys": {"charge": {"type": "number", "range": [2, 1]}}, )") + kLayer + "}", "range must be finite and increasing");
		Check(!Parse(R"({"layers":[{"texture":"a.dds"}]})").layers[0].sceneVisibility,"scene visibility default off");
		Check(Parse(R"({"layers":[{"texture":"a.dds","lighting":true,"sceneVisibility":true}]})").layers[0].sceneVisibility,"ordinary scene visibility opt-in");
		MustFail(R"({"layers":[{"texture":"a.dds","sceneVisibility":1}]})","sceneVisibility must be boolean or object");
		Check(Parse(R"({"layers":[{"texture":"a.dds","sceneVisibility":{"minimumCoverage":0.75}}]})").layers[0].sceneMinimumCoverage==.75f,"scene visibility per-layer coverage");
		Check(Parse(R"({"layers":[{"texture":"a.dds","sceneVisibility":{}}]})").layers[0].sceneMinimumCoverage==.25f,"scene visibility object defaults");
		Check(Parse(R"({"layers":[{"texture":"a.dds","sceneVisibility":{"shadowAttenuation":0.15}}]})").layers[0].sceneShadowAttenuation==.15f,"scene visibility per-layer shadow attenuation");
		Check(Parse(R"({"layers":[{"texture":"a.dds","sceneVisibility":true}]})").layers[0].sceneShadowAttenuation==0.f,"scene visibility shadow attenuation defaults off");
		MustFail(R"({"layers":[{"texture":"a.dds","sceneVisibility":{"shadowAttenuation":1.1}}]})","shadowAttenuation must be in");
		MustFail(R"({"layers":[{"texture":"a.dds","sceneVisibility":{"shadowAttenuation":"0.15"}}]})","shadowAttenuation must be finite numeric");
		MustFail(R"({"layers":[{"texture":"a.dds","sceneVisibility":{"minimumCoverage":-0.1}}]})","minimumCoverage must be in");
		MustFail(R"({"layers":[{"texture":"a.dds","sceneVisibility":{"minimumCoverage":1.1}}]})","minimumCoverage must be in");
		MustFail(R"({"layers":[{"texture":"a.dds","sceneVisibility":{"minimumCoverage":"0.75"}}]})","minimumCoverage must be finite numeric");
		MustFail(R"({"layers":[{"texture":"a.dds","sceneVisibility":{"typo":0.75}}]})","sceneVisibility");
		MustFail(R"({"layers":[{"texture":"a.dds","sceneVisibility":true,"glass":{}}]})","sceneVisibility requires ordinary");
		MustFail(R"({"layers":[{"texture":"a.dds","sceneVisibility":true,"normalMap":"n.dds"}]})","sceneVisibility requires ordinary");
		MustFail(R"({"layers":[{"texture":"a.dds","sceneVisibility":true,"blend":"additive"}]})","sceneVisibility requires ordinary");
	}
	catch (const std::exception &error)
	{
		std::cout << "FAIL exception: " << error.what() << '\n';
		++failures;
	}
	std::cout << "trigger: " << (failures ? "failures" : "all checks passed") << " (" << failures << ")\n";
	return failures ? 1 : 0;
}

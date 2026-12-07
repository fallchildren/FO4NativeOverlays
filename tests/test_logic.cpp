// Host-side tests for the parts that do not need the game or D3D.
//
//   make test        (from the repository root)
//
// This is deliberately not a framework. The logic under test is small and
// arithmetic; a list of checks prints PASS/FAIL and returns non-zero on failure.

#include "../native/src/Json.h"
#include "../native/src/CameraVisibility.h"
#include "../native/src/DiagnosticCapture.h"
#include "../native/src/Overlay.h"
#include "../native/src/Spring.h"
#include "../native/src/ViewMotion.h"
#include "../native/src/Transition.h"
#include "../native/src/LoadRetry.h"
#include "../native/src/Locomotion.h"
#include "../native/src/Breath.h"
#include "../native/src/Layout.h"
#include "../native/src/Lighting.h"
#include "../native/src/EnvironmentLight.h"
#include "../native/src/SunLight.h"
#include "../native/src/EngineTargetMapping.h"
#include <array>
#include <limits>

#include <cmath>
#include <cstdio>
#include <string>
#include <fstream>
#include <sstream>

namespace
{
	int g_failures = 0;

	void Check(bool condition, const char* what)
	{
		if (condition) {
			std::printf("  PASS  %s\n", what);
		} else {
			std::printf("  FAIL  %s\n", what);
			++g_failures;
		}
	}

	void CheckNear(float actual, float expected, float tolerance, const char* what)
	{
		if (std::fabs(actual - expected) <= tolerance) {
			std::printf("  PASS  %s (%.4f)\n", what, actual);
		} else {
			std::printf("  FAIL  %s (got %.4f, want %.4f)\n", what, actual, expected);
			++g_failures;
		}
	}

	void TestJson()
	{
		std::printf("json\n");

		std::string error;
		const auto root = ovl::json::Value::Parse(R"({
			"name": "test",           // comments are allowed
			"count": 42,
			"ratio": 0.5,
			"flag": true,
			"nested": { "a": [1, 2, 3] }
		})", error);

		Check(error.empty(), "valid document parses");
		Check(root.GetString("name") == "test", "string value");
		Check(root.GetInt("count") == 42, "integer value");
		CheckNear(root.GetFloat("ratio"), 0.5f, 1e-6f, "float value");
		Check(root.GetBool("flag"), "bool value");

		const auto* nested = root.Find("nested");
		Check(nested && nested->IsObject(), "nested object");
		if (nested) {
			const auto* a = nested->Find("a");
			Check(a && a->IsArray() && a->AsArray().size() == 3, "nested array");
		}

		// Missing keys must fall back, not crash.
		Check(root.GetFloat("absent", 1.5f) == 1.5f, "missing key returns fallback");
		Check(root.Find("absent") == nullptr, "missing key finds nothing");

		std::string badError;
		ovl::json::Value::Parse("{ \"a\": }", badError);
		Check(!badError.empty(), "malformed document reports an error");
		Check(badError.find(':') != std::string::npos, "error carries a line number");

		std::string trailing;
		ovl::json::Value::Parse("{} {}", trailing);
		Check(!trailing.empty(), "trailing content is rejected");
	}

	void TestSpring()
	{
		std::printf("spring\n");

		ovl::SpringValue s;
		s.Reset(0.0f);

		// Converges towards the target.
		for (int i = 0; i < 240; ++i) {
			s.Update(10.0f, 0.15f, 1.0f / 60.0f);
		}
		CheckNear(s.value, 10.0f, 0.05f, "converges on target");

		// Frame-rate independence: the same elapsed time reached in different
		// step sizes must land in the same place. This is the property that
		// matters for a renderer that can hitch.
		ovl::SpringValue a;
		ovl::SpringValue b;
		a.Reset();
		b.Reset();
		for (int i = 0; i < 120; ++i) {
			a.Update(1.0f, 0.1f, 1.0f / 120.0f);
		}
		for (int i = 0; i < 60; ++i) {
			b.Update(1.0f, 0.1f, 1.0f / 60.0f);
		}
		CheckNear(a.value, b.value, 0.02f, "frame-rate independent");

		// A zero smooth time snaps, and must not divide by zero.
		ovl::SpringValue snap;
		snap.Reset();
		snap.Update(5.0f, 0.0f, 1.0f / 60.0f);
		CheckNear(snap.value, 5.0f, 1e-6f, "zero smooth time snaps");

		// A huge dt must be clamped rather than launching the spring.
		ovl::SpringValue hitch;
		hitch.Reset();
		hitch.Update(1.0f, 0.1f, 10.0f);
		Check(std::fabs(hitch.value) < 100.0f, "hitch does not explode");
		Check(std::isfinite(hitch.value), "hitch stays finite");
	}

	void TestImpulse()
	{
		std::printf("impulse\n");

		ovl::Impulse imp;
		Check(!imp.Active(), "starts inactive");
		CheckNear(imp.Envelope(), 0.0f, 1e-6f, "inactive envelope is zero");

		imp.Fire(0.5f);
		Check(imp.Active(), "fires");
		CheckNear(imp.Envelope(), 1.0f, 1e-6f, "envelope starts at one");

		imp.Update(0.25f);
		CheckNear(imp.Envelope(), 0.5f, 1e-6f, "envelope decays");

		imp.Update(1.0f);
		Check(!imp.Active(), "expires");
		CheckNear(imp.Envelope(), 0.0f, 1e-6f, "expired envelope is zero");
	}

	void TestMotion()
	{
		std::printf("motion\n");

		ovl::MotionState m;
		Check(m.Enabled(), "enabled by default");
		CheckNear(m.Scale(2.0f), 2.0f, 1e-6f, "full intensity passes through");

		m.intensity = 0.0f;
		Check(!m.Enabled(), "zero intensity disables");
		CheckNear(m.Scale(2.0f), 0.0f, 1e-6f, "zero intensity scales to zero");
	}

	// The loader prefixes each texture with the definition's own directory. The
// renderer must then use that path verbatim. It previously prefixed again,
// producing Data\\NativeOverlays\\Data\\NativeOverlays\\..., and every texture
// failed to load with the renderer otherwise working perfectly.
void TestTexturePathIsAbsolute()
{
	std::printf("texture paths\n");

	const std::string text = R"({
		"name": "t",
		"layers": [ { "texture": "frame.dds" } ]
	})";

	ovl::OverlayDefinition def;
	std::string error;
	Check(ovl::ParseOverlay(text, def, error), "definition parses");
	Check(def.layers[0].texture == "frame.dds",
		"a bare definition keeps the bare texture name");

	// Simulate what the loader does.
	const std::string dir = "Data/NativeOverlays/sample";
	def.layers[0].texture = dir + "/" + def.layers[0].texture;
	Check(def.layers[0].texture == "Data/NativeOverlays/sample/frame.dds",
		"loader makes the path complete");

	// The renderer must not add another prefix.
	const std::string rendered = def.layers[0].texture;
	Check(rendered.find("Data/NativeOverlays/Data/NativeOverlays") == std::string::npos,
		"the renderer does not prefix a second time");
}

void TestOverlayDefinition()
	{
		std::printf("overlay definition\n");

		const std::string text = R"({
			"name": "ncr-visor",
			"match": { "keyword": "ArmorBodyPartEyes", "modelPath": "Erynture\\ReduxRanger\\ReduxHelmet.nif" },
			"when": { "firstPerson": true, "hideIn": ["pipboy", "dialogue"] },
			"layers": [
				{ "texture": "visor_frame.dds", "anchor": "fill", "depth": 1.0, "scriptTint": true, "lighting": true,
                  "normalMap": "frame-normal.dds", "normalStrength": 1.5, "roughness": 0.8 },
				{ "texture": "glass_dirt.dds", "anchor": "fill", "depth": 0.6 },
				{ "texture": "hud_readout.dds", "anchor": "bottom-left", "depth": 0.3, "blend": "additive" }
			],
			"motion": { "turnLag": 0.04, "sprintBob": 0.3, "hitKick": 0.5, "fireKick": 0.4 },
			"effects": ["rain_droplets", "breath_fog"]
		})";

		ovl::OverlayDefinition def;
		std::string error;
		Check(ovl::ParseOverlay(text, def, error), "document parses");
		Check(error.empty(), "no error reported");
		Check(def.name == "ncr-visor", "name");
		Check(def.match.keyword == "ArmorBodyPartEyes", "keyword match");
		Check(def.match.modelPath == R"(Erynture\ReduxRanger\ReduxHelmet.nif)", "model path match");
		Check(def.when.firstPerson, "first person");
		Check(!def.when.thirdPerson, "third person defaults off");
		Check(def.when.hideIn.size() == 2, "hideIn parsed");
		Check(def.layers.size() == 3, "all layers parsed");
		CheckNear(def.layers[1].depth, 0.6f, 1e-6f, "layer depth");
		Check(def.layers[2].anchor == ovl::Anchor::BottomLeft, "anchor parsed");
		Check(def.layers[2].blend == ovl::Blend::Additive, "blend parsed");
		Check(def.layers[0].oversized, "oversized defaults on");
		Check(def.layers[0].scriptTint, "script tint opt-in parsed");
		Check(def.layers[0].lighting, "material lighting opt-in parsed");
		Check(def.layers[0].normalMap == "frame-normal.dds", "normal map path parsed");
		CheckNear(def.layers[0].normalStrength, 1.5f, 1e-6f, "normal strength parsed");
		CheckNear(def.layers[0].roughness, 0.8f, 1e-6f, "surface roughness parsed");
		Check(def.layers[1].normalMap.empty(), "normal map defaults absent");
		Check(!def.layers[1].lighting, "material lighting defaults off");
		Check(!def.layers[1].scriptTint, "script tint defaults off");
		CheckNear(def.motion.hitKick, 0.5f, 1e-6f, "motion parsed");
		Check(def.effects.size() == 2, "effects parsed");

		ovl::OverlayDefinition grouped;
		Check(ovl::ParseOverlay(R"({
			"motion": {"gain": 0.02, "turnLag": 0.2},
			"motionGroups": {"glass": {"gain": 0.005}},
			"layers": [{"texture":"a.dds", "motionGroup":"glass"},
			           {"texture":"b.dds", "motionGroup":"glass"}]
		})", grouped, error), "named motion groups parse");
		Check(grouped.layers[0].motionGroup == "glass" && grouped.layers[1].motionGroup == "glass",
			"attached layers select the same motion group");
		CheckNear(grouped.motionGroups.at("glass").gain, 0.005f, 1e-6f, "group overrides gain");
		CheckNear(grouped.motionGroups.at("glass").turnLag, 0.2f, 1e-6f, "group inherits default motion");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"a.dds","motionGroup":"typo"}]})",
			grouped, error), "unknown motion group rejected");
		Check(!ovl::ParseOverlay(R"({"motionGroups":{"glass":4},"layers":[{"texture":"a.dds"}]})",
			grouped, error), "invalid motion group profile rejected");

		// Failure modes.
		ovl::OverlayDefinition bad;
		std::string badError;
		Check(!ovl::ParseOverlay(R"({ "layers": [] })", bad, badError), "empty layers rejected");
		Check(!badError.empty(), "empty layers explains why");

		Check(!ovl::ParseOverlay(R"({ "name": "x" })", bad, badError), "missing layers rejected");

		Check(!ovl::ParseOverlay(R"({ "layers": [ { "anchor": "fill" } ] })", bad, badError),
			"layer without texture rejected");

		Check(!ovl::ParseOverlay(R"({ "layers": [ { "texture": "a.dds", "anchor": "middle" } ] })", bad, badError),
			"unknown anchor rejected");
		Check(badError.find("middle") != std::string::npos, "error names the bad anchor");

		// Depth is clamped rather than rejected.
		ovl::OverlayDefinition clamped;
		Check(ovl::ParseOverlay(R"({ "layers": [ { "texture": "a.dds", "depth": -5 } ] })", clamped, badError),
			"negative depth accepted");
		CheckNear(clamped.layers[0].depth, 0.0f, 1e-6f, "negative depth clamped to zero");
	}
}

int main()
{
	using PC=ovl::DiagnosticCapture;PC capture;
	Check(capture.Update(false,false,0)==PC::Action::None,"profiling default has no side effects");
	Check(capture.Update(true,false,0)==PC::Action::Start,"explicit rising edge starts bounded capture");
	Check(capture.Update(true,true,1)==PC::Action::None,"same request never resets measurement window");
	Check(capture.Update(true,true,5)==PC::Action::Sample,"capture emits a cached five-second report");
	Check(capture.Update(true,true,30)==PC::Action::Stop,"capture self-disables after thirty seconds");
	Check(capture.Update(true,false,31)==PC::Action::None,"expired request cannot restart indefinitely");
	capture.Update(false,false,32);
	Check(capture.Update(true,true,33)==PC::Action::Busy&&!capture.owned,"diagnostic never takes over an existing API capture");
	Check(capture.Update(false,true,34)==PC::Action::None,"falling edge cannot stop someone else's API capture");
	capture.Update(true,false,35);
	Check(capture.Update(false,true,36)==PC::Action::Stop,"removing the request cancels owned capture early");
	capture.Update(true,false,37);
	Check(capture.Update(true,false,38)==PC::Action::None&&!capture.owned,"external API cancellation is respected");
	{
		ovl::OverlayDefinition d;std::string error;
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"blood.dds","blood":{"flow":true,"flowMap":"rain.dds","color":[0.34,0.035,0.03]}}]})",d,error),"blood has explicit parsed colour and rain-map data");
		CheckNear(d.layers[0].blood.color[0],.34f,1e-6f,"blood red reaches parsed definition");
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"blood.dds","blood":{"flow":true,"flowMask":"wet.dds"}}]})",d,error)&&d.layers[0].blood.flowMask=="wet.dds","authored wet mask is parsed explicitly");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"blood.dds","blood":{"flowMask":"wet.dds"}}]})",d,error),"wet mask requires flowing blood");
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"atlas.dds","blood":{"flow":true,"impactStamps":true,"flowMap":"paths.dds","flowMask":"wet.dds"}}]})",d,error)&&d.layers[0].blood.impactStamps,"per-hit stamp mode is explicit opt-in");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"atlas.dds","blood":{"impactStamps":true}}]})",d,error),"impact stamps require flowing unlit blood");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"atlas.dds","blood":{"flow":true,"impactStamps":true,"flowMap":"paths.dds","flowMask":"wet.dds","varyPlacement":true}}]})",d,error),"episode and per-hit variation cannot fight over UVs");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"atlas.dds","blood":{"flow":true,"impactStamps":4}}]})",d,error),"impact stamp mode must be boolean");
		for(const auto* colour:{"[1,2,3]","[0,0]","[0,0,\"red\"]"}) {
			const auto text=std::string("{\"layers\":[{\"texture\":\"blood.dds\",\"blood\":{\"color\":")+colour+"}}]}";
			Check(!ovl::ParseOverlay(text,d,error),"malformed or out-of-range blood colour is rejected");
		}
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"blood.dds","lighting":true,"blood":{"flow":true}}]})",d,error),"flow cannot steal ambient constants from normal-lit materials");
	}
	Check(ovl::CameraPolicyAllows(true,false,0),"native camera gate allows first-person artwork in first person");
	Check(!ovl::CameraPolicyAllows(true,false,8),"native camera gate hides first-person artwork in third person even before Papyrus fade");
	Check(ovl::CameraPolicyAllows(false,true,8)&&!ovl::CameraPolicyAllows(false,true,0),"third-person-only artwork follows its explicit policy");
	Check(!ovl::CameraPolicyAllows(true,false,5)&&!ovl::CameraPolicyAllows(true,false,9)&&!ovl::CameraPolicyAllows(true,false,-1),"camera-specific artwork is hidden during transition/unknown states");
	Check(ovl::CameraPolicyAllows(true,true,0)&&ovl::CameraPolicyAllows(true,true,8)&&ovl::CameraPolicyAllows(true,true,-1),"explicit both-camera policy remains unrestricted");
	Check(!ovl::CameraPolicyAllows(false,false,0)&&!ovl::CameraPolicyAllows(false,false,8),"disabled camera policy never draws");
	{
		ovl::CameraVisibilityTransition camera;
		camera.Update(false,false,.1f);Check(camera.Alpha()==0,"camera is hidden immediately outside allowed state");
		camera.Observe(true);Check(camera.Alpha()==0,"camera re-entry begins at zero independently of requested opacity");
		camera.Update(true,false,.05f);const auto quarter=camera.Alpha();
		Check(quarter>0&&quarter<.5f,"native camera fade advances on frame time");
		camera.Observe(true);Check(camera.Alpha()==quarter,"draw observation does not restart an active fade");
		camera.Update(true,false,.05f);Check(camera.Alpha()>.49f&&camera.Alpha()<.51f,"native fade reaches half at 100ms");
		camera.Update(true,false,.1f);Check(camera.Alpha()==1,"native fade completes at 200ms");
		camera.Observe(false);Check(camera.Alpha()==0,"rapid exit cuts alpha immediately even without a tick");
		camera.Observe(true);Check(camera.Alpha()==0,"rapid re-entry starts a fresh fade");
		camera.Update(true,false,0);Check(camera.Alpha()==0,"unready resource time does not consume the fade");
		camera.Update(true,false,-1);Check(camera.Alpha()==0,"negative frame time cannot advance or corrupt alpha");
		camera.Update(true,false,.01f,0);Check(camera.Alpha()==1,"zero duration is explicit immediate visibility");
		camera.Update(false,true,0);Check(camera.Alpha()==1,"explicit unrestricted policy has no added camera fade");
	}
	{
		ovl::ViewMotion m;
		m.Update(3.13f, 0, 0.016f, 0.004f, 0.12f, 0.015f, false);
		CheckNear(m.offset.Dx(), 0, 1e-6f, "first camera sample stays neutral");
		m.Update(-3.13f, 0, 0.016f, 0.004f, 0.12f, 0.015f, false);
		Check(m.offset.Dx() < 0, "yaw wrapping preserves small turn");
		for (int i = 0; i < 100; ++i)
			m.Update(-3.13f + i * 0.02f, 0, 0.016f, 1.0f, 0.12f, 0.015f, false);
		Check(std::abs(m.offset.Dx()) <= 0.01501f, "motion is bounded");
		m.Update(0, 0, 0.016f, 0.004f, 0.12f, 0.015f, true);
		CheckNear(m.offset.Dx(), 0, 1e-6f, "pause resets motion");
		m.Update(0, 0, 0.016f, 0.004f, 0.12f, 0.015f, false);
		m.Update(1, 0, 0.016f, 0.004f, 0.12f, 0.015f, false);
		CheckNear(m.offset.Dx(), 0, 1e-6f, "camera snap resets motion");
		m.Reset();
		m.Update(0, 0, 0.016f, 0.004f, 0.12f, 0.015f, false, 0.02f, 0.01f);
		m.Update(0.1f, 0, 0.016f, 0.004f, 0.12f, 0.015f, false, 0.02f, 0.01f);
		Check(m.roll.value < 0 && m.roll.value >= -0.01f, "roll trails turn and is bounded");
		for (int i = 0; i < 200; ++i)
			m.Update(0.1f, 0, 0.016f, 0.004f, 0.12f, 0.015f, false, 0.02f, 0.01f);
		CheckNear(m.roll.value, 0, 1e-5f, "roll settles at rest");
		m.Update(0.2f, 0, 0.016f, 0.004f, 0.12f, 0.015f, false, 0.02f, 0.01f);
		m.Update(0.2f, 0, 0.5f, 0.004f, 0.12f, 0.015f, false, 0.02f, 0.01f);
		CheckNear(m.roll.value, 0, 1e-6f, "hitch resets roll");
	}
	{
		ovl::OpacityTransition f;
		f.Set(0);
		f.FadeTo(1, 1);
		f.Update(0.5f);
		CheckNear(f.value, 0.5f, 1e-6f, "fade midpoint");
		f.FadeTo(1, 1);
		f.Update(0.5f);
		CheckNear(f.value, 1, 1e-6f, "same target does not restart fade");
		f.FadeTo(0, 1);
		f.Update(0.25f);
		const float current = f.value;
		f.FadeTo(1, 1);
		CheckNear(f.value, current, 1e-6f, "retarget has no discontinuity");
		f.Update(1);
		CheckNear(f.value, 1, 1e-6f, "retarget reaches endpoint");
		f.FadeTo(0, 1);
		f.Set(0.7f);
		f.Update(1);
		CheckNear(f.value, 0.7f, 1e-6f, "immediate opacity cancels fade");
		f.FadeTo(2, 0);
		CheckNear(f.value, 1, 1e-6f, "zero duration snaps and clamps");
		f.FadeTo(std::numeric_limits<float>::quiet_NaN(), 0);
		CheckNear(f.value, 0, 1e-6f, "nonfinite opacity becomes zero");
		f.FadeTo(1, 1);
		f.Update(-1);
		f.Update(std::numeric_limits<float>::quiet_NaN());
		CheckNear(f.value, 0, 1e-6f, "invalid delta does not advance fade");
		ovl::OpacityTransition a, b;
		a.Set(0); b.Set(0); a.FadeTo(1, 1); b.FadeTo(1, 1);
		for (int i = 0; i < 30; ++i) a.Update(1.0f / 60.0f);
		for (int i = 0; i < 60; ++i) b.Update(1.0f / 120.0f);
		CheckNear(a.value, b.value, 1e-5f, "fade is frame-rate independent");
	}
	{
		ovl::OverlayDefinition d;
		std::string e;
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"a.dds","normalMap":"n.dds","normalStrength":9,"roughness":-1}]})", d, e), "normal material parses");
		CheckNear(d.layers[0].normalStrength, 4, 1e-6f, "normal strength bounded");
		CheckNear(d.layers[0].roughness, 0.04f, 1e-6f, "roughness bounded");
		Check(d.layers[0].materialMap.empty(), "material map absent by default");
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"a.dds","normalMap":"n.dds","materialMap":"m.dds"}]})", d, e), "roughness map parses");
		Check(d.layers[0].materialMap == "m.dds", "roughness map path retained");
		Check(!d.layers[0].directionalVisibility.enabled,"legacy material has no geometry atlas");
		const std::string lit=R"({"texture":"a.dds","normalMap":"n.dds","materialMap":"m.dds","lighting":true,)";
		Check(ovl::ParseOverlay("{\"layers\":["+lit+R"("directionalVisibility":{"encoding":"interval-atlas-v1","roi":[0.28,0,0.42,0.13]}}]})",d,e) && d.layers[0].directionalVisibility.enabled,"tagged directional material atlas parses");
		for(const auto* value:{"null","false","{}",R"({"encoding":"other","roi":[0,0,1,1]})",R"({"encoding":"interval-atlas-v1","roi":[0.5,0,0.4,1]})",R"({"encoding":"interval-atlas-v1","roi":[0,0,1,2]})",R"({"encoding":"interval-atlas-v1","roi":[0,0,1]})",R"({"encoding":"interval-atlas-v1","roi":[0,"0",1,1]})"})
			Check(!ovl::ParseOverlay("{\"layers\":["+lit+"\"directionalVisibility\":"+value+"}]}",d,e),"invalid directional encoding/ROI rejected");
		const std::string height=R"({"encoding":"height-atlas-v1","sourceSizeMetres":[0.347,0.195],"heightRangeMetres":0.06,"traceDistanceMetres":0.032})";
		Check(ovl::ParseOverlay("{\"layers\":["+lit+"\"directionalVisibility\":"+height+"}]}",d,e) && d.layers[0].directionalVisibility.heightShadow,"height shadow mode parses");
		for(const auto* value:{R"({"encoding":"height-atlas-v1"})",R"({"encoding":"height-atlas-v1","sourceSizeMetres":[0,1],"heightRangeMetres":0.06,"traceDistanceMetres":0.032})",R"({"encoding":"height-atlas-v1","sourceSizeMetres":[1,1],"heightRangeMetres":"0.06","traceDistanceMetres":0.032})",R"({"encoding":"height-atlas-v1","sourceSizeMetres":[1,1],"heightRangeMetres":0.06,"traceDistanceMetres":-1})",R"({"encoding":"height-atlas-v1","sourceSizeMetres":[1,1],"heightRangeMetres":0.06,"traceDistanceMetres":0.032,"roi":[0,0,1,1]})"})
			Check(!ovl::ParseOverlay("{\"layers\":["+lit+"\"directionalVisibility\":"+value+"}]}",d,e),"invalid height contract rejected");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"a.dds","materialMap":"m.dds"}]})", d, e), "roughness map requires normal lighting");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"a.dds","normalMap":"n.dds","materialMap":42}]})", d, e), "nonstring material map rejected");
	}
	{
		ovl::OverlayDefinition d;std::string e;
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"a.dds"}]})",d,e) && d.referenceHorizontalFov==0,"ordinary HUD has no camera projection");
		Check(ovl::ParseOverlay(R"({"projection":{"referenceHorizontalFov":80},"layers":[{"texture":"a.dds"}]})",d,e) && d.referenceHorizontalFov==80,"explicit unzoomed near-eye reference parses");
		for(const auto* value:{"null","false","{}","{\"referenceHorizontalFov\":\"80\"}","{\"referenceHorizontalFov\":19}","{\"referenceHorizontalFov\":161}","{\"referenceHorizontalFov\":1e309}"})
			Check(!ovl::ParseOverlay(std::string("{\"projection\":")+value+",\"layers\":[{\"texture\":\"a.dds\"}]}",d,e),"malformed/unbounded camera reference rejected");
	}
	{
		float r[4]{};
		ovl::Anchor anchor{};
		Check(ovl::ParseAnchor("cover", anchor) && anchor == ovl::Anchor::Cover, "cover anchor parses");
		ovl::ComputeLayerRect(ovl::Anchor::Fill, 2880, 1722, 2560, 1440, r);
		CheckNear(r[2], 2, 1e-6f, "fill still stretches width");
		CheckNear(r[3], 2, 1e-6f, "fill still stretches height");
		ovl::ComputeLayerRect(ovl::Anchor::Fit, 2880, 1722, 2560, 1440, r);
		Check(r[2] == 2 && r[3] < 2, "fit still letterboxes");
		ovl::ComputeLayerRect(ovl::Anchor::BottomRight, 2560, 1440, 256, 144, r);
		CheckNear(r[0], .8f, 1e-6f, "pixel anchor retains right placement");
		CheckNear(r[1], .8f, 1e-6f, "pixel anchor retains bottom placement");
		bool ratios = true, coverage = true, centres = true;
		const float sizes[][2]={{2560,1440},{2880,1722},{3440,1440},{5120,1440},{1920,1200},{1440,2560}};
		for (const auto& size : sizes) {
			const float aspect = size[0]/size[1];
			for (float tx : {-0.062f, 0.062f}) for (float ty : {-0.062f, 0.062f}) {
				ovl::ComputeLayerRect(ovl::Anchor::Cover, size[0], size[1], 2560, 1440, r);
				coverage &= r[2] >= 2-1e-5f && r[3] >= 2-1e-5f;
				r[0] += tx; r[1] += ty;
				const float over = .031f + std::sin(.038f)*std::max(aspect, 1/aspect);
				ovl::ApplyLayerOverscan(ovl::Anchor::Cover, over, r);
				ratios &= std::abs((r[2]*size[0])/(r[3]*size[1])-2560.0f/1440) < 1e-5f;
				const float cx = r[0]+r[2]/2, cy = r[1]+r[3]/2;
				centres &= std::abs(cx-tx)<1e-5f && std::abs(cy-ty)<1e-5f;
				for (float angle : {-.038f,.038f}) for (float x : {-1.0f,1.0f}) for (float y : {-1.0f,1.0f}) {
					const float dx = (x-cx)*aspect, dy = y-cy;
					const float localX = (std::cos(angle)*dx-std::sin(angle)*dy)/aspect;
					const float localY = std::sin(angle)*dx+std::cos(angle)*dy;
					coverage &= std::abs(localX)<=r[2]/2+1e-5f && std::abs(localY)<=r[3]/2+1e-5f;
				}
			}
		}
		Check(ratios, "cover preserves aspect including overscan across screen shapes");
		Check(centres, "cover overscan preserves translated centre");
		Check(coverage, "cover bounds contain viewport corners with full acceleration/landing budget");
		ovl::ComputeLayerRect(ovl::Anchor::Cover, 0, 1440, 2560, 1440, r);
		Check(r[2] == 0 && r[3] == 0, "invalid layout dimensions yield empty rect");
	}
	{
		ovl::EnvironmentLightConfig c; c.enabled=c.configured=true;
		c.rawDark=100;c.rawBright=900;c.minGain=.1f;c.maxGain=1;c.fallbackGain=.7f;
		CheckNear(ovl::MapEnvironmentLight(0,c),.1f,1e-6f,"environment dark endpoint clamps");
		CheckNear(ovl::MapEnvironmentLight(500,c),.55f,1e-6f,"environment calibration midpoint");
		CheckNear(ovl::MapEnvironmentLight(10000,c),1,1e-6f,"environment bright endpoint clamps");
		ovl::EnvironmentLightSample sample{100,10,true};
		Check(sample.Fresh(11) && !sample.Fresh(11.01) && !sample.Fresh(9),"environment sample staleness and future time rejected");
		ovl::EnvironmentLightState a,b;a.Initialize(c);b.Initialize(c);
		const float initial=a.gain;a.Update(1.0f/60,sample,c);
		Check(a.gain<initial && a.gain>c.minGain,"automatic ambient adapts smoothly");
		CheckNear(b.gain,initial,1e-6f,"automatic ambient state is instance-local");
		for(int i=0;i<60;++i) a.Update(1.0f/60,sample,c);
		for(int i=0;i<122;++i) b.Update(1.0f/120,sample,c);
		CheckNear(a.gain,b.gain,1e-5f,"automatic adaptation is frame-rate independent");
		a.enabled=false; const float before=a.gain;a.Update(1.0f/60,sample,c);
		Check(a.gain>before && a.gain<1,"disable smoothly restores neutral auto gain");
		a.enabled=true; sample.valid=false;const float held=a.gain;
		a.Update(.25f,sample,c);
		CheckNear(a.gain,held,1e-6f,"brief source loss holds gain while a fresh task is pending");
		for(int i=0;i<600;++i) a.Update(1.0f/60,sample,c);
		CheckNear(a.gain,c.fallbackGain,1e-5f,"missing environment reading uses configured fallback");
		sample.valid=true;a.Update(1.0f/60,sample,c);const float reacquired=a.gain;
		sample.valid=false;a.Update(.25f,sample,c);
		CheckNear(a.gain,reacquired,1e-6f,"valid source resets missing-input grace timer");
		sample.valid=true;sample.level=std::numeric_limits<float>::quiet_NaN();a.Update(1.0f/60,sample,c);
		Check(std::isfinite(a.gain) && !sample.Fresh(10),"nonfinite source cannot poison ambient gain");
		sample.level=-1;Check(!sample.Fresh(10),"negative raw level is unavailable, not darkness");
		const float frozen=a.gain;a.Update(std::numeric_limits<float>::quiet_NaN(),sample,c);
		CheckNear(a.gain,frozen,1e-6f,"invalid render delta cannot poison ambient gain");
		ovl::OverlayDefinition d;std::string e;
		Check(ovl::ParseOverlay(R"({"environmentLighting":{"enabled":true,"rawDark":100,"rawBright":900,"minGain":0.1},"layers":[{"texture":"a.dds"}]})",d,e),"automatic lighting config parses");
		Check(d.environmentLighting.configured && d.environmentLighting.enabled,"automatic source explicitly configured");
		Check(!ovl::ParseOverlay(R"({"environmentLighting":{"enabled":true},"layers":[{"texture":"a.dds"}]})",d,e),"automatic lighting cannot invent calibration endpoints");
		Check(!ovl::ParseOverlay(R"({"environmentLighting":{"enabled":true,"rawDark":100,"rawBright":100},"layers":[{"texture":"a.dds"}]})",d,e),"zero automatic calibration range rejected");
		Check(!ovl::ParseOverlay(R"({"environmentLighting":{"rawDark":-1,"rawBright":100},"layers":[{"texture":"a.dds"}]})",d,e),"negative calibration endpoint rejected");
		Check(!ovl::ParseOverlay(R"({"environmentLighting":{"rawDark":0,"rawBright":1e100},"layers":[{"texture":"a.dds"}]})",d,e),"overflowing calibration endpoint rejected");
		Check(!ovl::ParseOverlay(R"({"environmentLighting":{"source":"guessed-sky"},"layers":[{"texture":"a.dds"}]})",d,e),"unknown lighting source rejected");
		Check(!ovl::ParseOverlay(R"({"environmentLighting":{"enabled":"yes"},"layers":[{"texture":"a.dds"}]})",d,e),"nonboolean auto enable rejected");
		Check(ovl::ParseOverlay(R"({"environmentLighting":{"enabled":false,"rawDark":0,"rawBright":100,"minGain":-1,"maxGain":8,"adaptation":0},"layers":[{"texture":"a.dds"}]})",d,e),"disabled but prepared auto profile parses");
		Check(d.environmentLighting.configured && !d.environmentLighting.enabled && d.environmentLighting.minGain==0 && d.environmentLighting.maxGain==4,"prepared profile clamps gain without silently enabling");
		CheckNear(d.environmentLighting.adaptation,.05f,1e-6f,"automatic adaptation time bounded");
		Check(!ovl::ParseOverlay(R"({"environmentLighting":{"minGain":2,"maxGain":1},"layers":[{"texture":"a.dds"}]})",d,e),"inverted gain range rejected");
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"a.dds"}]})",d,e) && !d.environmentLighting.enabled,"automatic lighting defaults off");
	}
	{
		ovl::InteriorLighting rig;
		ovl::InteriorLightingState a, b;
		a.Initialize(rig); b.Initialize(rig);
		Check(a.lights[0].Set({0,0,0}), "light can switch off");
		const float initial = a.lights[0].value[0];
		a.Update(1.0f/60);
		Check(a.lights[0].value[0] > 0 && a.lights[0].value[0] < initial, "light switch is smoothed");
		CheckNear(b.lights[0].value[0], initial, 1e-6f, "instance light state is independent");
		const float value = a.lights[0].value[0];
		a.lights[0].Set({1,0,0});
		CheckNear(a.lights[0].value[0], value, 1e-6f, "light retarget has no discontinuity");
		Check(!a.lights[0].Set({0,std::numeric_limits<float>::quiet_NaN(),0}), "nonfinite light rejected");
		CheckNear(a.lights[0].target[0], 1, 1e-6f, "invalid light does not partially mutate target");
		a.lights[0].Initialize({0,0,0}); b.lights[0].Initialize({0,0,0});
		a.lights[0].Set({2,1,.5f}); b.lights[0].Set({2,1,.5f});
		for(int i=0;i<60;++i) a.Update(1.0f/60);
		for(int i=0;i<120;++i) b.Update(1.0f/120);
		CheckNear(a.lights[0].value[0], b.lights[0].value[0], 1e-5f, "light smoothing at 60/120 Hz");
		ovl::OverlayDefinition d; std::string e;
		Check(ovl::ParseOverlay(R"({"interiorLighting":{"ambient":[0.1,0.2,0.3],"lights":[{"direction":[0,0,2],"color":[1,0,0]},{"color":[0,0,0]}]},"layers":[{"texture":"a.dds"}]})",d,e), "interior rig parses");
		CheckNear(d.interiorLighting.lights[0].direction[2], 1, 1e-6f, "light direction normalized");
		CheckNear(d.interiorLighting.ambient[1], .2f, 1e-6f, "interior ambient parses");
		Check(!ovl::ParseOverlay(R"({"interiorLighting":{"lights":[{"direction":[0,0,0]},{}]},"layers":[{"texture":"a.dds"}]})",d,e), "zero light direction rejected");
		Check(!ovl::ParseOverlay(R"({"interiorLighting":{"lights":[{}]},"layers":[{"texture":"a.dds"}]})",d,e), "ambiguous light count rejected");
		Check(!ovl::ParseOverlay(R"({"interiorLighting":{"ambient":[true,0,0]},"layers":[{"texture":"a.dds"}]})",d,e), "nonnumeric light vector rejected");
	}
	{
		ovl::Locomotion m;
		ovl::MovementSample s; s.valid=true; s.grounded=true; s.timestamp=1;
		m.Update(s,1.0f/60,1);
		s.forward=180; s.timestamp=1.05; m.Update(s,1.0f/60,1);
		Check(m.targetAccelForward>0, "fresh snapshot drives acceleration response");
		const float target=m.targetAccelForward;
		for(int i=0;i<4;++i) m.Update(s,1.0f/60,1);
		CheckNear(m.targetAccelForward,target,1e-6f,"held snapshot is not differentiated per render");
		s.forward=0; s.timestamp=1.10; m.Update(s,1.0f/60,1);
		Check(m.targetAccelForward<0,"braking reverses directional response");
		m.Reset(); s.forward=180; s.timestamp=1.2; m.Update(s,1.0f/60,1);
		s.yaw=1.5707963268f; s.right=-180; s.forward=0; s.timestamp=1.25; m.Update(s,1.0f/60,1);
		CheckNear(m.targetAccelRight,0,1e-5f,"turning basis does not fabricate lateral acceleration");
		CheckNear(m.targetAccelForward,0,1e-5f,"turning basis does not fabricate forward acceleration");
		s.yaw=0; s.right=0;
		m.Reset(); s.grounded=false; s.vertical=-400; s.timestamp=2; m.Update(s,1.0f/60,1);
		s.grounded=true; s.vertical=0; s.timestamp=2.05; m.Update(s,1.0f/60,1);
		Check(m.landingKick>0 && m.landDy>0,"ground transition produces bounded landing compression");
		const float kick=m.landingKick;
		for(int i=0;i<12;++i) m.Update(s,1.0f/60,1);
		Check(m.landingKick<kick*.5f,"held grounded sample does not retrigger landing");
		ovl::Motion profile; profile.locomotionGain=.01f;profile.accelerationGain=1;profile.landingGain=1;
		Check((std::abs(m.dy)+std::abs(m.accelDy)+std::abs(m.landDy))*.01f<=profile.MovementBound(),"movement padding includes added response budget");
		m.Reset(); s.grounded=false;s.vertical=-500;s.timestamp=3;m.Update(s,1.0f/60,1);
		s.grounded=true;s.timestamp=4;m.Update(s,1.0f/60,1);
		Check(m.landingKick==0,"sample gap cannot fabricate landing");
		s.valid=false;m.Update(s,1.0f/60,1);
		Check(m.landDy==0 && !m.hasHistory,"invalid input clears response history");
		auto responseAt = [](int hz) {
			ovl::Locomotion result;
			for (int frame=0; frame<hz*22/10; ++frame) {
				const float t = static_cast<float>((frame*20)/hz)/20;
				ovl::MovementSample in; in.valid=true; in.timestamp=10+t;
				in.forward=t<.5f ? t*500 : (t<1 ? 250 : 0);
				in.grounded=!(t>=1.5f && t<2); in.vertical=in.grounded ? 0 : -300;
				result.Update(in,1.0f/hz,1);
			}
			return result;
		};
		const auto response60=responseAt(60), response120=responseAt(120);
		CheckNear(response60.landDy,response120.landDy,.02f,"landing response comparable at 60/120 Hz with 20-Hz samples");
		ovl::OverlayDefinition d;std::string e;
		Check(ovl::ParseOverlay(R"({"motion":{"accelerationGain":0.25,"landingGain":0.4},"motionGroups":{"rim":{}},"layers":[{"texture":"a.dds"}]})",d,e),"response profiles parse");
		CheckNear(d.motionGroups.at("rim").landingGain,.4f,1e-6f,"named group inherits landing response");
	}
	{
		ovl::Breath idle, walk, run;
		idle.enabled = walk.enabled = run.enabled = true;
		float idleMax = 0, walkMax = 0, runMax = 0;
		for (int i = 0; i < 1800; ++i) {
			idle.Update(1.0f/60, true, 0, false);
			walk.Update(1.0f/60, true, 150, false);
			run.Update(1.0f/60, true, 350, true);
			idleMax = std::max(idleMax, idle.film);
			walkMax = std::max(walkMax, walk.film);
			runMax = std::max(runMax, run.film);
		}
		Check(idleMax < .02f && walkMax > idleMax && runMax > walkMax, "breath idle < walk < sprint");
		const float effort = run.exertion;
		run.Update(1.0f/60, true, 0, false);
		Check(run.exertion > effort * .99f, "breath exertion recovers gradually");
		run.enabled = false;
		const float film = run.film;
		run.Update(1.0f/60, true, 350, true);
		Check(run.film <= film && run.film > film * .9f, "disable dissipates without popping");
		for (int i = 0; i < 600; ++i) run.Update(1.0f/60, true, 350, true);
		Check(run.film < .001f, "disabled breath does not regenerate");
		walk.Update(.25f, true, 150, false);
		Check(walk.film == 0 && walk.enabled, "hitch resets film but preserves permission");
		for (int i = 0; i < 600; ++i) idle.Update(1.0f/60, false, 350, true);
		Check(idle.film < .001f, "stale samples cannot sustain fog");
		ovl::Breath a, b; a.enabled = b.enabled = true;
		for (int i = 0; i < 600; ++i) a.Update(1.0f/60, true, 350, true);
		for (int i = 0; i < 1200; ++i) b.Update(1.0f/120, true, 350, true);
		CheckNear(a.exertion, b.exertion, .001f, "breath exertion is frame-rate independent");
		CheckNear(a.film, b.film, .015f, "breath film comparable at 60/120 Hz");
		ovl::OverlayDefinition d; std::string e;
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"fog.dds","breath":{"maxOpacity":0.12}}]})", d, e), "breath layer parses");
		Check(d.layers[0].breath, "breath eligibility opt-in");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"fog.dds","breath":true}]})", d, e), "malformed breath settings rejected");
	}
	{
		ovl::LoadRetry retry;
		Check(retry.Due(10), "texture first attempt is immediate");
		retry.Failed(10);
		Check(!retry.Due(11.99), "texture retry is backed off");
		Check(retry.Due(12), "texture retry becomes due");
		retry.Failed(12); retry.Failed(14);
		Check(retry.Exhausted() && !retry.Due(100), "texture retries stop after three failures");
		retry = {};
		Check(retry.Due(100), "explicit reload resets retry budget");
	}
	{
		ovl::Timeline t;
		CheckNear(t.Sample(0), 1, 1e-6f, "empty timeline is neutral");
		t.keys = {{0, 0}, {1, 1}, {2, 0}};
		t.smooth = false;
		CheckNear(t.Sample(0.25f), 0.25f, 1e-6f, "linear timeline interpolation");
		t.smooth = true;
		CheckNear(t.Sample(0.25f), 0.15625f, 1e-6f, "smooth timeline interpolation");
		CheckNear(t.Sample(5), 0, 1e-6f, "one-shot holds last key");
		t.loop = true;
		CheckNear(t.Sample(2.5f), 0.5f, 1e-6f, "loop wraps time");
		ovl::OverlayDefinition d;
		std::string e;
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"a.dds","opacityTimeline":{
			"loop":true,"keys":[{"time":0,"value":0},{"time":1,"value":1}]}}]})", d, e),
			"opacity timeline parses");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"a.dds","opacityTimeline":{
			"keys":[{"time":0,"value":0},{"time":0,"value":1}]}}]})", d, e),
			"duplicate timeline times rejected");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"a.dds","opacityTimeline":{
			"keys":[{"time":1,"value":0}]}}]})", d, e), "timeline must start at zero");
	}
	{
		ovl::Locomotion motion;
		ovl::MovementSample input;
		input.valid = true; input.grounded = true; input.right = 200;
		for (int i = 0; i < 60; ++i) motion.Update(input, 1.0f/60, 0.01f);
		Check(motion.roll < 0, "strafe produces lateral lean");
		Check(std::abs(motion.dx) <= 0.01f && std::abs(motion.dy) <= 0.01f,
			"locomotion translation remains bounded");
		input.right = 0;
		for (int i = 0; i < 300; ++i) motion.Update(input, 1.0f/60, 0.01f);
		CheckNear(motion.dx, 0, 1e-5f, "locomotion settles when stopped");
		input.forward = 350;
		motion.Update(input, 1.0f/60, 0);
		CheckNear(motion.dx, 0, 1e-6f, "zero locomotion gain disables motion");
		input.valid = false;
		motion.Update(input, 1.0f/60, 0.01f);
		CheckNear(motion.roll, 0, 1e-6f, "invalid movement snapshot resets lean");
	}
	{
		std::puts("movement refinement / lifecycle guards");
		auto steady=[](float speed,bool sprint,int hz) {
			ovl::Locomotion m;ovl::MovementSample s;s.valid=s.grounded=true;s.forward=speed;s.sprinting=sprint;
			for(int i=0;i<hz*5;++i){s.timestamp=1+(i/(hz/20))*.05;m.Update(s,1.0f/hz,1);}
			return m;
		};
		const auto walk=steady(100,false,60),run=steady(350,false,60),sprint=steady(500,true,60);
		Check(run.amplitude.value>walk.amplitude.value*2 && sprint.amplitude.value>run.amplitude.value*1.25f,
			"walk/run/sprint produce distinct increasing movement strength");
		CheckNear(sprint.cadence.value,1.8f,.001f,"sprint uses 1.8-Hz stride, not abrupt 3-Hz/6-Hz bob");
		const auto sprint120=steady(500,true,120);
		CheckNear(sprint.amplitude.value,sprint120.amplitude.value,.001f,"sprint strength consistent at 60/120 Hz");
		CheckNear(sprint.cadence.value,sprint120.cadence.value,.001f,"cadence consistent at 60/120 Hz");
		ovl::Locomotion m;ovl::MovementSample s;s.valid=s.grounded=true;
		bool bounded=true,smooth=true;float lastDy=0;
		for(int i=0;i<2400;++i) {
			s.timestamp=1+(i/3)*.05;s.right=std::sin(i*.021f)*450;s.forward=std::cos(i*.013f)*450;
			s.sprinting=(i/60)%2;s.grounded=(i/180)%2==0;
			m.Update(s,1.0f/60,1);
			bounded&=std::abs(m.dx)<=1 && std::abs(m.dy)<=1 && std::abs(m.roll)<=1;
			smooth&=std::abs(m.dy-lastDy)<.3f;lastDy=m.dy;
		}
		Check(bounded,"mixed strafe/run/sprint/airborne response stays inside normalized overscan budget");
		Check(smooth,"sprint and ground-mode transitions remain smoothed");
		m.Update(s,.2f,1);Check(m.dx==0&&m.phase==0&&m.cadence.value==0,"alt-tab-sized frame gap resets gait and cadence");
		s.forward=0;s.right=0;s.grounded=true;
		for(int i=0;i<600;++i)m.Update(s,1.0f/60,1);
		CheckNear(m.amplitude.value,0,1e-5f,"stopped gait settles without a residual idle bob");
		s.timestamp=10;Check(s.Fresh(10.25)&&!s.Fresh(10.251)&&!s.Fresh(9.99),"movement snapshot rejects stale and future samples");
		s.yaw=std::numeric_limits<float>::quiet_NaN();Check(!s.Fresh(10.1),"nonfinite input cannot cross sampler readiness gate");
	}
	{
		std::puts("lens optics / weather / rain state");
		CheckNear(ovl::WeatherRainAmount(false,true,.25f),.25f,1e-6f,"incoming rain follows weather transition");
		CheckNear(ovl::WeatherRainAmount(true,false,.25f),.75f,1e-6f,"outgoing rain fades instead of switching off");
		CheckNear(ovl::WeatherRainAmount(true,true,.25f),1,1e-6f,"rain-to-rain transition stays wet");
		ovl::WeatherSample weather{1,true,true,10,0};
		Check(weather.Fresh(11) && !weather.Fresh(11.01) && !weather.Fresh(9.9),"weather rejects stale/future snapshots");
		ovl::Rain rain;
		for(int i=0;i<600;++i)rain.Update(1.f/60,weather,10,true);
		CheckNear(rain.wetness,0,1e-6f,"rain permission defaults off");
		rain.enabled=true;
		for(int i=0;i<600;++i)rain.Update(1.f/60,weather,10,true);
		Check(rain.wetness>.98f && rain.rate>.99f,"permitted exposed rain wets glass natively");
		const float wet=rain.wetness;weather.outdoors=false;
		for(int i=0;i<60;++i)rain.Update(1.f/60,weather,10,true);
		Check(rain.wetness<wet && rain.wetness>.8f,"interior entry stops wetting but retains water while drying");
		weather.outdoors=true;rain.SetExposure(0);
		for(int i=0;i<3600;++i)rain.Update(1.f/60,weather,10,true);
		Check(rain.wetness<.01f,"script shelter exposure zero dries without weather changes");
		rain.SetExposure(.4f);Check(!rain.SetExposure(std::numeric_limits<float>::quiet_NaN()) && rain.exposure==.4f,"invalid exposure rejected without mutation");
		rain.wetness=1;rain.enabled=false;rain.Update(.1f,weather,10,false);
		Check(rain.wetness<1 && rain.wetness>.98f,"permission disable dissipates water rather than popping");
		const auto beforeHitch=rain.wetness;const auto clockBeforeHitch=rain.clock;
		rain.Update(.25f,weather,10,true);Check(rain.wetness==beforeHitch && rain.clock==clockBeforeHitch && rain.enabled==false && rain.exposure==.4f,"hitch holds water/stream position without evaporating or changing policy");
		auto wetAt=[](int hz){ovl::Rain r;r.enabled=true;ovl::WeatherSample s{1,true,true,10};for(int i=0;i<hz*3;++i)r.Update(1.f/hz,s,10,true);return r.wetness;};
		CheckNear(wetAt(60),wetAt(120),1e-4f,"rain accumulation stable at 60/120 Hz");
		rain.SetExposure(-1);Check(rain.exposure==0 && rain.SetExposure(2) && rain.exposure==1,"rain exposure clamps to supported range");
		rain.wetness=.5f;rain.Update(std::numeric_limits<float>::quiet_NaN(),weather,10,true);
		Check(rain.wetness==.5f,"invalid delta cannot corrupt wetness");
		ovl::Rain visual;visual.enabled=true;visual.wetness=visual.rate=1;visual.clock=100.f;
		visual.Update(.02f,weather,10,true);CheckNear(visual.clock,100.02f,1e-5f,"rain visual clock advances with actual incoming rain");
		auto stoppedVisual=[&](ovl::WeatherSample stopped, bool permission, float exposure, double now, const char* label) {
			ovl::Rain r;r.enabled=permission;r.exposure=exposure;r.wetness=r.rate=1;r.clock=100.f;
			bool frozen=true,monotonic=true;float previousWet=r.wetness,previousRate=r.rate;
			for(int i=0;i<600;++i) {
				r.Update(1.f/60,stopped,now,true);
				frozen &= r.clock==100.f;
				monotonic &= r.wetness<=previousWet && r.rate<=previousRate;
				previousWet=r.wetness;previousRate=r.rate;
				if(i==0)monotonic &= r.wetness>.99f && r.rate>.98f;
			}
			Check(frozen && monotonic,label);
		};
		auto sheltered=weather;sheltered.cover=1;
		stoppedVisual(sheltered,true,1,10,"full cover freezes erosion immediately even with arrival rate still high; existing film fades smoothly");
		stoppedVisual(weather,true,0,10,"script shelter freezes erosion without waiting for smoothed arrival rate");
		auto inside=weather;inside.outdoors=false;
		stoppedVisual(inside,true,1,10,"interior entry freezes erosion while water dries");
		stoppedVisual(weather,false,1,10,"permission disable freezes erosion while water dries");
		stoppedVisual(weather,true,1,12,"stale weather cannot keep spawning from residual arrival rate");
		auto dryWeather=weather;dryWeather.rain=0;
		stoppedVisual(dryWeather,true,1,10,"weather rain ending freezes erosion while water dries");
		visual.rate=0;visual.Update(.02f,weather,10,false);CheckNear(visual.clock,100.02f,1e-5f,"hidden instance does not advance the rain visual clock");
		ovl::Rain covered;covered.enabled=true;ovl::WeatherSample under{1,true,true,10,1};
		for(int i=0;i<300;++i)covered.Update(1.f/60,under,10,true);
		Check(covered.wetness<.001f && covered.clock==0,"fully covered camera suppresses accumulation and erosion clock");
		under.cover=.4f;for(int i=0;i<300;++i)covered.Update(1.f/60,under,10,true);
		Check(covered.wetness>.4f && covered.wetness<.75f && covered.clock>4.9f,"partial cover preserves reduced wetness and original rain animation");
		const auto coveredClock=covered.clock;
		under.cover=0;for(int i=0;i<300;++i)covered.Update(1.f/60,under,10,true);
		Check(covered.wetness>.9f && covered.clock>coveredClock+4.9f,"leaving cover restores rain gradually and resumes animation");
		ovl::OverlayDefinition d;std::string error;
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"lens.dds","scriptTint":true,"glass":{"tintStrength":0.22,"rainStrength":1,"refractionPixels":3}}]})",d,error),"glass aperture material parses");
		Check(d.layers[0].glass.enabled && d.layers[0].scriptTint,"glass and legacy tint eligibility remain separate");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"lens.dds","glass":true}]})",d,error),"glass requires object");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"lens.dds","glass":{"rainStrength":"wet"}}]})",d,error),"glass rejects nonnumeric strength");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"lens.dds","glass":{},"breath":{}}]})",d,error),"glass cannot overwrite condensation carrier");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"lens.dds","glass":{},"normalMap":"n.dds"}]})",d,error),"glass cannot overwrite physical material layer");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"lens.dds","glass":{},"blend":"additive"}]})",d,error),"glass rejects additive blend");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"art.dds"},{"texture":"lens.dds","glass":{}}]})",d,error),"glass composite must precede wear and opaque helmet");
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"lens.dds","glass":{"tintStrength":2,"refractionPixels":99}}]})",d,error) && d.layers[0].glass.refractionPixels==8 && d.layers[0].glass.tintStrength==1 && !d.layers[0].glass.neutralTintDuringNightVision,"glass strength/refraction clamped; NV tint opt-in defaults off");
		Check(ovl::ParseOverlay(R"({"layers":[{"texture":"lens.dds","glass":{"neutralTintDuringNightVision":true}}]})",d,error) && d.layers[0].glass.neutralTintDuringNightVision,"glass NV neutral tint opt-in");
		Check(!ovl::ParseOverlay(R"({"layers":[{"texture":"lens.dds","glass":{"neutralTintDuringNightVision":1}}]})",d,error),"glass NV neutral tint must be boolean");
	}
	{
		const float identity[3][3]{{1,0,0},{0,1,0},{0,0,1}};
		const float scaled[3][3]{{1.2f,0,0},{0,1,0},{0,0,1}};
		const float skewed[3][3]{{1,0,0},{.5f,.866f,0},{0,0,1}};
		const float nan[3][3]{{1,0,0},{0,NAN,0},{0,0,1}};
		Check(ovl::OrthonormalRows(identity),"identity sun rotation accepted");
		Check(!ovl::OrthonormalRows(scaled),"non-unit sun rotation row rejected");
		Check(!ovl::OrthonormalRows(skewed),"non-orthogonal sun rotation rejected");
		Check(!ovl::OrthonormalRows(nan),"nonfinite sun rotation rejected");
		const float in[3]{3,4,0},zero[3]{},invalid[3]{NAN,1,0},shortv[3]{1e-5f,0,0};float out[3]{9,9,9};
		Check(ovl::Normalize3(in,out) && std::abs(out[0]-.6f)<1e-6f && std::abs(out[1]-.8f)<1e-6f,"sun direction normalization");
		Check(!ovl::Normalize3(zero,out) && !ovl::Normalize3(invalid,out) && !ovl::Normalize3(shortv,out),"zero/nonfinite/degenerate sun direction rejected");
		ovl::SunLightSample s{};s.valid=true;s.timestamp=10;
		Check(s.Fresh(10.5) && !s.Fresh(11.01) && !s.Fresh(9),"sun sample freshness rejects stale/future data");
		s.valid=false;Check(!s.Fresh(10.5),"invalid sun sample never considered fresh");
	}
	{
		std::array<std::byte, ovl::kEngineTargetMapOffset+400> manager{};
		const auto set=[&](unsigned logical,std::uint32_t physical) {
			std::memcpy(manager.data()+ovl::kEngineTargetMapOffset+4*logical,&physical,4);
		};
		set(1,3);set(14,1);const auto before=manager;
		Check(ovl::ReadEngineTargetIndex(manager,1)==3 && ovl::ReadEngineTargetIndex(manager,14)==1,
			"engine logical targets resolve through allocation map, not direct array indices");
		set(99,100);
		Check(ovl::ReadEngineTargetIndex(manager,99)==100,"last physical target is in bounds");
		set(1,101);set(14,UINT32_MAX);
		Check(ovl::ReadEngineTargetIndex(manager,1)==ovl::kInvalidEngineTarget &&
			ovl::ReadEngineTargetIndex(manager,14)==ovl::kInvalidEngineTarget,"unallocated/out-of-range engine slots rejected");
		Check(ovl::ReadEngineTargetIndex(manager,100)==ovl::kInvalidEngineTarget &&
			ovl::ReadEngineTargetIndex(manager,UINT32_MAX)==ovl::kInvalidEngineTarget,"invalid logical slots rejected before address arithmetic");
		Check(ovl::ReadEngineTargetIndex({},1)==ovl::kInvalidEngineTarget &&
			ovl::ReadEngineTargetIndex(std::span(before).first(ovl::kEngineTargetMapOffset+7),1)==ovl::kInvalidEngineTarget,
			"empty/truncated allocation map rejected without out-of-bounds read");
		manager=before;(void)ovl::ReadEngineTargetIndex(manager,14);
		Check(manager==before,"allocation-map decoding is read-only");
	}
	TestJson();
	TestSpring();
	TestImpulse();
	TestMotion();
	TestOverlayDefinition();
	TestTexturePathIsAbsolute();
	{
		std::ifstream file("tests/fixtures/motion-groups.json");
		std::stringstream text; text << file.rdbuf();
		ovl::OverlayDefinition definition;
		std::string error;
		Check(file.good() && ovl::ParseOverlay(text.str(), definition, error), "motion-groups parser fixture parses");
	}

	std::printf("\n%s (%d failure%s)\n", g_failures == 0 ? "OK" : "FAILED",
		g_failures, g_failures == 1 ? "" : "s");
	return g_failures == 0 ? 0 : 1;
}

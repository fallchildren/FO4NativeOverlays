// NativeOverlays - F4SE plugin that renders eye-wear overlays without Scaleform.
//
// Why this exists: the Scaleform-based Overlays framework routes everything
// through a Papyrus-driven custom menu. That brings flicker on every menu open,
// a hard dependency on SWF content, save-visible quest state, and a hardcoded
// "root1.Overlay.instance3" instance path. Drawing the overlay ourselves removes
// all of it.
//
// Papyrus owns policy. Native owns pre-UI composition, bounded asynchronous
// resources, per-frame motion/lighting and lifecycle invalidation.

#include "F4SE/F4SE.h"
#include "RE/Fallout.h"
#include "REX/LOG.h"

#include "DrawPoint.h"
#include "BloodProbe.h"
#include "Papyrus.h"
#include "Renderer.h"
#include "MovementInputs.h"
#include "NightVisionEvaluation.h"
#include "Settings.h"

#include "version.h"

namespace
{
	void OnF4SEMessage(F4SE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg) {
			return;
		}

		switch (a_msg->type) {
		case F4SE::MessagingInterface::kGameDataReady:
			{
				REX::INFO("game data ready");
				try {ovl::InstallBloodHitListener();}catch(...){REX::WARN("blood hits: registration failed; no scan fallback");}

				auto* renderer = ovl::Renderer::GetSingleton();

				// Present first: it is the fallback and also validates the device.
				if (!renderer->Install()) {
					REX::ERROR("failed to install the Present hook");
				}

				try {
					const auto settings=ovl::GetRuntimeSettings();
					if(settings.nightVision || settings.diagnostics) ovl::InstallNightVisionEvaluationProbe();
				} catch (...) {
					ovl::ResetNightVisionEvaluationProbe(false);
					REX::WARN("NV hook setup failed; original NV retained");
				}

				// Then the before-UI point, which is what puts the overlay *under*
				// the HUD. If it cannot be installed we keep drawing at Present,
				// which is visible but on top of everything.
				const auto point = ovl::InstallBeforeUIHook();
				switch (point) {
				case ovl::DrawPoint::AfterUI:
					REX::INFO("draw point: Render_UI entry (HUD should render over the overlay)");
					break;
				case ovl::DrawPoint::BeforeUI:
					REX::INFO("draw point: after Render_PostUI");
					break;
				default:
					REX::WARN("draw point: Present (overlay above the HUD)");
					break;
				}
				// Deliberately no auto-load. Overlays are shown by Papyrus via
				// NativeOverlays.Show(), so scanning the folder here would draw
				// every definition at once and fight whatever the script wants.
				// This also removes the always-on test pattern.
				renderer->SetVisible(false);
				REX::INFO("ready; waiting for a script to call NativeOverlays.Show()");
			}
			break;
		case F4SE::MessagingInterface::kPreLoadGame:
			ovl::SetBloodHitSession(false);
			ovl::ResetNightVisionEvaluationProbe(false);
			ovl::ResetMovementInputs(false);
			ovl::Renderer::GetSingleton()->ResetSession();
			ovl::Renderer::GetSingleton()->ResetMotion();
			break;
		case F4SE::MessagingInterface::kPostLoadGame:
			try {ovl::InstallBloodHitListener();}catch(...){REX::WARN("blood hits: post-load registration failed");}
			ovl::SetBloodHitSession(true);
			ovl::ResetNightVisionEvaluationProbe(true);
			ovl::ResetMovementInputs(true);
			ovl::Renderer::GetSingleton()->ResetMotion();
			REX::INFO("post load game");
			break;
		case F4SE::MessagingInterface::kNewGame:
			try {ovl::InstallBloodHitListener();}catch(...){REX::WARN("blood hits: new-game registration failed");}
			ovl::SetBloodHitSession(true);
			ovl::ResetNightVisionEvaluationProbe(true);
			ovl::ResetMovementInputs(true);
			ovl::Renderer::GetSingleton()->ResetSession();
			ovl::Renderer::GetSingleton()->ResetMotion();
			REX::INFO("new game");
			break;
		default:
			break;
		}
	}
}

F4SE_PLUGIN_VERSION = []() noexcept {
	F4SE::PluginVersionData v{};
	v.PluginVersion({ NO_VERSION_MAJOR, NO_VERSION_MINOR, NO_VERSION_PATCH, 0 });
	v.PluginName("NativeOverlays");
	v.AuthorName("fallchildren");
	v.UsesSigScanning(false);
	v.UsesAddressLibrary(true);
	v.HasNoStructUse(false);
	v.IsLayoutDependent(true);
	v.CompatibleVersions({ F4SE::RUNTIME_LATEST });
	v.MinimumRequiredXSEVersion({ 0, 7, 0, 0 });
	return v;
}();

F4SE_PLUGIN_LOAD(const F4SE::LoadInterface* a_f4se)
{
	F4SE::Init(a_f4se, { .trampoline = false });

	std::string settingsError;
	if(!ovl::LoadRuntimeSettings(ovl::kSettingsPath,settingsError))
		REX::WARN("settings rejected: {}; authored lighting/original NV retained",settingsError);
	const auto settings=ovl::GetRuntimeSettings();
	REX::INFO("settings: engineLighting={} nightVision={} diagnostics={} (startup only)",settings.engineLighting,settings.nightVision,settings.diagnostics);
	REX::INFO("NativeOverlays " NO_VERSION_STRING " loaded");
	REX::INFO("runtime features: smoothed gait / async DDS / atomic resource sets / session invalidation");
	REX::INFO("glass features: lens transmission / pre-HUD scene refraction / Toadstorm droplet/rivulet refraction / weather rain / script exposure");
	REX::INFO("engineering features: nonblocking GPU timestamps / atomic owned definition reload / ordered instances / SEH unwind guards");
	REX::INFO("runtime {}", a_f4se->RuntimeVersion().string());
	REX::INFO("F4SE {}", a_f4se->F4SEVersion().string());

	// Papyrus is the control surface: scripts decide when an overlay is shown,
	// so the plugin needs no item binding of its own.
	if (const auto* papyrus = F4SE::GetPapyrusInterface()) {
		if (!papyrus->Register(ovl::papyrus::Register)) {
			REX::ERROR("failed to register the Papyrus bindings");
		}
	} else {
		REX::WARN("no Papyrus interface; overlays can only be driven internally");
	}

	if (const auto* messaging = F4SE::GetMessagingInterface()) {
		if (!messaging->RegisterListener(OnF4SEMessage)) {
			REX::ERROR("failed to register the messaging listener");
			return false;
		}
	} else {
		REX::ERROR("no messaging interface");
		return false;
	}

	return true;
}

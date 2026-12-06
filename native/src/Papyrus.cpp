// Public owned-instance Papyrus contract. Equipment/menu/camera/gameplay policy
// belongs to the consumer. Renderer internals and development helpers are not ABI.
// Declarations and frozen baseline: scripts/Source/NativeOverlays.psc, docs/api-v1.json.
#include "Papyrus.h"
#include "RE/Fallout.h"
#include "REX/LOG.h"
#include "Renderer.h"
#include "version.h"
#include <string>

namespace
{
	ovl::Renderer* R() { return ovl::Renderer::GetSingleton(); }
	std::string GetFrameworkVersion(std::monostate) { return NO_VERSION_STRING; }
	std::int32_t CreateInstance(std::monostate, std::string owner, std::string path)
	{ return R()->CreateInstance(owner, path); }
	bool ReleaseInstance(std::monostate, std::string owner, std::int32_t handle)
	{ return R()->ReleaseInstance(owner, handle); }
	bool SetInstanceVisible(std::monostate, std::string owner, std::int32_t handle, bool visible)
	{ return R()->SetInstanceVisible(owner, handle, visible); }

	// Declarative intents (3.0). Return values are policy results: false means the
	// definition did not declare the key, or the value was refused.
	bool SetInstanceIntent(std::monostate, std::string owner, std::int32_t handle, std::string key, bool value)
	{ return R()->SetInstanceIntent(owner, handle, key, value); }

	bool SetInstanceNumber(std::monostate, std::string owner, std::int32_t handle, std::string key, float value)
	{ return R()->SetInstanceNumber(owner, handle, key, value); }

	bool ClearInstanceIntent(std::monostate, std::string owner, std::int32_t handle, std::string key)
	{ return R()->ClearInstanceIntent(owner, handle, key); }
	bool FadeInstanceOpacity(std::monostate, std::string owner, std::int32_t handle, float target, float seconds)
	{ return R()->FadeInstanceOpacity(owner, handle, target, seconds); }
	bool SetInstanceBreathEnabled(std::monostate, std::string owner, std::int32_t handle, bool enabled)
	{ return R()->SetInstanceBreathEnabled(owner, handle, enabled); }
	bool SetInstanceRainEnabled(std::monostate, std::string owner, std::int32_t handle, bool enabled)
	{ return R()->SetInstanceRainEnabled(owner, handle, enabled); }
	bool SetInstanceRainExposure(std::monostate, std::string owner, std::int32_t handle, float exposure)
	{ return R()->SetInstanceRainExposure(owner, handle, exposure); }
	bool SetInstanceLightColor(std::monostate, std::string owner, std::int32_t handle, std::int32_t slot, float red, float green, float blue)
	{ return R()->SetInstanceLightColor(owner, handle, slot, red, green, blue); }
	bool SetInstanceInteriorAmbient(std::monostate, std::string owner, std::int32_t handle, float red, float green, float blue)
	{ return R()->SetInstanceInteriorAmbient(owner, handle, red, green, blue); }
	bool SetInstanceAutoLighting(std::monostate, std::string owner, std::int32_t handle, bool enabled)
	{ return R()->SetInstanceAutoLighting(owner, handle, enabled); }
	bool SetInstanceParam(std::monostate, std::string owner, std::int32_t handle, std::int32_t slot, float value)
	{ return R()->SetInstanceParam(owner, handle, slot, value); }
	bool RestartInstanceTimeline(std::monostate, std::string owner, std::int32_t handle, std::int32_t layer)
	{ return R()->RestartInstanceTimeline(owner, handle, layer); }
	bool SetInstanceOrder(std::monostate, std::string owner, std::int32_t handle, std::int32_t order)
	{ return R()->SetInstanceOrder(owner, handle, order); }
	std::int32_t GetInstanceOrder(std::monostate, std::string owner, std::int32_t handle)
	{ return R()->GetInstanceOrder(owner, handle); }
	std::string GetInstanceState(std::monostate, std::string owner, std::int32_t handle)
	{ return R()->GetInstanceState(owner, handle); }
	bool ReloadInstance(std::monostate, std::string owner, std::int32_t handle, std::string path)
	{ return R()->ReloadInstance(owner, handle, path); }
	std::string GetInstancePath(std::monostate, std::string owner, std::int32_t handle)
	{ return R()->GetInstancePath(owner, handle); }
	std::string GetInstanceRequestedPath(std::monostate, std::string owner, std::int32_t handle)
	{ return R()->GetInstanceRequestedPath(owner, handle); }
	std::string GetInstanceReloadState(std::monostate, std::string owner, std::int32_t handle)
	{ return R()->GetInstanceReloadState(owner, handle); }
	std::string GetInstanceLastError(std::monostate, std::string owner, std::int32_t handle)
	{ return R()->GetInstanceLastError(owner, handle); }
	std::string DescribeInstance(std::monostate, std::string owner, std::int32_t handle)
	{ return R()->DescribeInstance(owner, handle); }
	bool SetMotionIntensity(std::monostate, float value)
	{ R()->SetMotionIntensity(value); return true; }
	float GetMotionIntensity(std::monostate) { return R()->GetMotionIntensity(); }
	bool ResetMotion(std::monostate) { R()->ResetMotion(); return true; }
	bool ReloadTextures(std::monostate) { R()->ReloadTextures(); return true; }
	bool SetProfilingEnabled(std::monostate, bool enabled)
	{ R()->SetProfilingEnabled(enabled); return true; }
	std::string GetProfilingStats(std::monostate) { return R()->GetProfilingStats(); }
}

namespace ovl::papyrus
{
	bool Register(RE::BSScript::IVirtualMachine* a_vm)
	{
		if (!a_vm) {
			REX::ERROR("Papyrus: no virtual machine");
			return false;
		}
		constexpr const char* kScript = "NativeOverlays";
		a_vm->BindNativeMethod(kScript, "GetVersion", GetFrameworkVersion);
		a_vm->BindNativeMethod(kScript, "CreateInstance", CreateInstance);
		a_vm->BindNativeMethod(kScript, "ReleaseInstance", ReleaseInstance);
		a_vm->BindNativeMethod(kScript, "SetInstanceVisible", SetInstanceVisible);
		a_vm->BindNativeMethod(kScript, "SetInstanceIntent", SetInstanceIntent);
		a_vm->BindNativeMethod(kScript, "SetInstanceNumber", SetInstanceNumber);
		a_vm->BindNativeMethod(kScript, "ClearInstanceIntent", ClearInstanceIntent);
		a_vm->BindNativeMethod(kScript, "FadeInstanceOpacity", FadeInstanceOpacity);
		a_vm->BindNativeMethod(kScript, "SetInstanceBreathEnabled", SetInstanceBreathEnabled);
		a_vm->BindNativeMethod(kScript, "SetInstanceRainEnabled", SetInstanceRainEnabled);
		a_vm->BindNativeMethod(kScript, "SetInstanceRainExposure", SetInstanceRainExposure);
		a_vm->BindNativeMethod(kScript, "SetInstanceLightColor", SetInstanceLightColor);
		a_vm->BindNativeMethod(kScript, "SetInstanceInteriorAmbient", SetInstanceInteriorAmbient);
		a_vm->BindNativeMethod(kScript, "SetInstanceAutoLighting", SetInstanceAutoLighting);
		a_vm->BindNativeMethod(kScript, "SetInstanceParam", SetInstanceParam);
		a_vm->BindNativeMethod(kScript, "RestartInstanceTimeline", RestartInstanceTimeline);
		a_vm->BindNativeMethod(kScript, "SetInstanceOrder", SetInstanceOrder);
		a_vm->BindNativeMethod(kScript, "GetInstanceOrder", GetInstanceOrder);
		a_vm->BindNativeMethod(kScript, "GetInstanceState", GetInstanceState);
		a_vm->BindNativeMethod(kScript, "ReloadInstance", ReloadInstance);
		a_vm->BindNativeMethod(kScript, "GetInstancePath", GetInstancePath);
		a_vm->BindNativeMethod(kScript, "GetInstanceRequestedPath", GetInstanceRequestedPath);
		a_vm->BindNativeMethod(kScript, "GetInstanceReloadState", GetInstanceReloadState);
		a_vm->BindNativeMethod(kScript, "GetInstanceLastError", GetInstanceLastError);
		a_vm->BindNativeMethod(kScript, "DescribeInstance", DescribeInstance);
		a_vm->BindNativeMethod(kScript, "SetMotionIntensity", SetMotionIntensity);
		a_vm->BindNativeMethod(kScript, "GetMotionIntensity", GetMotionIntensity);
		a_vm->BindNativeMethod(kScript, "ResetMotion", ResetMotion);
		a_vm->BindNativeMethod(kScript, "ReloadTextures", ReloadTextures);
		a_vm->BindNativeMethod(kScript, "SetProfilingEnabled", SetProfilingEnabled);
		a_vm->BindNativeMethod(kScript, "GetProfilingStats", GetProfilingStats);
		REX::INFO("Papyrus: bound 31 native functions on '{}'", kScript);
		return true;
	}
}

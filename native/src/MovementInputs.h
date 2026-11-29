#pragma once
#include <string>
#include <cmath>
#include "EnvironmentLight.h"
#include "SunLight.h"
#include "DirectionalLighting.h"
#include "Rain.h"

namespace ovl
{
	struct MovementSample
	{
		float right{}, forward{}, vertical{}; // engine velocity units
		float yaw{}; // radians, basis used for right/forward velocity
		bool grounded{ false }, sprinting{ false }, valid{ false };
		double timestamp{};
		bool Fresh(double now) const noexcept {
			return valid && std::isfinite(now) && std::isfinite(timestamp) && timestamp>0 && now>=timestamp && now-timestamp<=.25 &&
				std::isfinite(right) && std::isfinite(forward) && std::isfinite(vertical) && std::isfinite(yaw);
		}
	};
	struct VisibilityViewSample
	{
		float hour{}, x{}, y{}, z{}, yaw{}, pitch{};
		unsigned cell{}, weather{}, menu{};
		double timestamp{};
		bool valid{};
	};
	// Opt-in diagnostic snapshot; all engine access remains on the task queue.
	void RequestVisibilityViewSample();
	VisibilityViewSample ReadVisibilityViewSample();
	// Request from the render hook; sampling runs on the F4SE game task queue.
	void RequestMovementSample();
	MovementSample ReadMovementSample();
	void RequestEnvironmentLightSample();
	EnvironmentLightSample ReadEnvironmentLightSample();
	// Read-only engine sun-light snapshot, queued. Uncalibrated world-space
	// data; renderer logging only until its convention is validated in game.
	void RequestSunLightSample();
	SunLightSample ReadSunLightSample();
	// Full world-camera basis, queued at up to 20Hz only for the opt-in PoC.
	void RequestLightCameraSample();
	LightCameraSample ReadLightCameraSample();
	void RequestWeatherSample();
	WeatherSample ReadWeatherSample();
	void ResetMovementInputs(bool enabled);
	// Diagnostic graph query: no assumed locomotion graph-variable names.
	bool ProbeAnimationVariable(const std::string& name);
	bool ProbeEnvironmentLight();
}

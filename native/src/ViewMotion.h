#pragma once

#include "Spring.h"
#include <cmath>

namespace ovl
{
	// Angles in radians; output is a fraction of screen width/height.
	// Kept independent of the engine so wrapping, snaps and pause are testable.
	struct ViewMotion
	{
		SpringOffset offset;
		SpringValue roll;
		float lastYaw{}, lastPitch{};
		bool sampled{ false };

		void Reset() noexcept { offset.Reset(); roll.Reset(); sampled = false; }

		void Update(float yaw, float pitch, float dt, float gain,
			float smoothTime, float maxOffset, bool suspended,
			float rollGain = 0.0f, float maxRoll = 0.0f) noexcept
		{
			if (suspended || !std::isfinite(yaw) || !std::isfinite(pitch) ||
				!std::isfinite(dt) || dt <= 0.0f || dt > 0.1f) {
				Reset();
				return;
			}
			if (!sampled) {
				lastYaw = yaw; lastPitch = pitch; sampled = true;
				return;
			}
			const float dy = std::remainder(yaw - lastYaw, 6.283185307f);
			const float dp = pitch - lastPitch;
			lastYaw = yaw; lastPitch = pitch;
			// Treat large discontinuities as camera snaps, not head motion.
			if (std::abs(dy) > 0.5f || std::abs(dp) > 0.5f) {
				offset.Reset();
				roll.Reset();
				return;
			}
			const float limit = std::max(0.0f, maxOffset);
			const float tx = std::clamp(-dy / dt * gain, -limit, limit);
			const float ty = std::clamp(dp / dt * gain, -limit, limit);
			offset.Update(tx, ty, smoothTime, dt);
			const float rollLimit = std::max(0.0f, maxRoll);
			roll.Update(std::clamp(-dy / dt * rollGain, -rollLimit, rollLimit), smoothTime, dt);
		}
	};
}

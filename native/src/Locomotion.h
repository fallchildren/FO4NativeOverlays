#pragma once
#include "Spring.h"
#include "MovementInputs.h"

namespace ovl
{
	// Velocity-driven fallback. Animation-synchronized gait can replace phase
	// generation later without changing the output consumed by rendering.
	struct Locomotion
	{
		SpringValue lateral, forward, amplitude, cadence, accelRight, accelForward, landingSpring;
		float phase{ 0 }, dx{ 0 }, dy{ 0 }, roll{ 0 };
		float accelDx{}, accelDy{}, landDy{}, landingKick{};
		float targetAccelRight{}, targetAccelForward{}, fallingSpeed{};
		MovementSample previous{};
		bool hasHistory{ false };
		void Reset() noexcept { *this = {}; }
		void Update(const MovementSample& input, float dt, float gain) noexcept
		{
			if (!input.valid || !std::isfinite(dt) || dt <= 0 || dt > 0.1f || gain <= 0) { Reset(); return; }
			const float speed = std::sqrt(input.right*input.right + input.forward*input.forward);
			// Reject gross discontinuities rather than interpreting teleports as gait.
			if (!std::isfinite(speed) || speed > 2000 || !std::isfinite(input.vertical) ||
				!std::isfinite(input.yaw) || !std::isfinite(input.timestamp) || (hasHistory && input.timestamp < previous.timestamp)) { Reset(); return; }
			// Differentiate snapshots, not render frames: a held 20-Hz sample must
			// not repeatedly trigger acceleration or a landing on a 120-Hz render.
			if (std::isfinite(input.timestamp) && input.timestamp > 0 &&
				(!hasHistory || input.timestamp > previous.timestamp)) {
				const double elapsed = input.timestamp - previous.timestamp;
				if (hasHistory && elapsed >= 0.02 && elapsed <= 0.25) {
					// Rotate old velocity into the new basis before differentiating:
					// looking/turning at constant world velocity is not acceleration.
					const float turn = std::remainder(input.yaw, 6.283185307f) - std::remainder(previous.yaw, 6.283185307f);
					const float cs = std::cos(turn), sn = std::sin(turn);
					const float oldRight = cs*previous.right - sn*previous.forward;
					const float oldForward = sn*previous.right + cs*previous.forward;
					targetAccelRight = std::clamp(static_cast<float>((input.right-oldRight)/elapsed/1800.0), -1.0f, 1.0f);
					targetAccelForward = std::clamp(static_cast<float>((input.forward-oldForward)/elapsed/1800.0), -1.0f, 1.0f);
					if (!previous.grounded && input.grounded)
						landingKick = std::max(landingKick, std::clamp((fallingSpeed-60.0f)/500.0f, 0.0f, 1.0f));
				} else {
					targetAccelRight = targetAccelForward = fallingSpeed = 0;
				}
				fallingSpeed = input.grounded ? 0.0f : std::max(fallingSpeed, std::max(0.0f, -input.vertical));
				previous = input;
				hasHistory = true;
			}
			accelRight.Update(targetAccelRight, .12f, dt);
			accelForward.Update(targetAccelForward, .12f, dt);
			landingSpring.Update(landingKick, .09f, dt);
			landingKick *= std::exp(-dt/.16f);
			accelDx = -.35f * std::clamp(accelRight.value, -1.0f, 1.0f);
			accelDy = .35f * std::clamp(accelForward.value, -1.0f, 1.0f);
			landDy = .65f * std::clamp(landingSpring.value, 0.0f, 1.0f);
			const float r = std::clamp(input.right / 350.0f, -1.0f, 1.0f);
			const float f = std::clamp(input.forward / 350.0f, -1.0f, 1.0f);
			lateral.Update(r, 0.16f, dt);
			forward.Update(f, 0.16f, dt);
			// One full stride per phase cycle; vertical response has two footfalls.
			// Smooth mode changes instead of switching abruptly to a 6-Hz sprint bob.
			const float moving = std::clamp((speed-8.0f)/342.0f, 0.0f, 1.0f);
			const float effort = input.sprinting ? 1.0f : .35f + .40f*moving;
			const float strength = input.grounded ? moving*effort : 0;
			amplitude.Update(strength, 0.20f, dt);
			const float frequency = input.grounded && speed>8 ?
				(input.sprinting ? 1.80f : 0.85f + .65f*moving) : 0;
			cadence.Update(frequency, .22f, dt);
			phase = std::fmod(phase + dt * std::clamp(cadence.value,0.0f,1.8f) * 6.283185307f, 6.283185307f);
			// Each normalized contribution stays inside the existing overscan bound.
			dx = gain * (-0.5f * lateral.value + 0.45f * amplitude.value * std::sin(phase));
			dy = gain * (0.25f * forward.value + 0.60f * amplitude.value * std::cos(phase * 2));
			roll = gain * (-.55f * lateral.value + .25f * amplitude.value * std::sin(phase));
		}
	};
}

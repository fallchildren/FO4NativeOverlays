// NativeOverlays - spring physics for parallax layer motion.
//
// Deliberately free of any game or D3D types so it can be unit tested on the
// host. Everything here is plain arithmetic.
//
// The overlay is a stack of layers. Each layer lags the camera by its own
// amount, which is what produces parallax: a distant visor frame barely moves,
// dust on the glass moves a lot.

#pragma once

#include <algorithm>
#include <cmath>

namespace ovl
{
	// A critically damped spring is chosen over a lerp because it is
	// frame-rate independent by construction and does not overshoot unless
	// asked to.
	//
	// Damping model: the classic "smooth damp" solution used in game cameras.
	//   omega  = 2 / smoothTime
	//   x      = omega * dt
	//   exp    = 1 / (1 + x + 0.48x^2 + 0.235x^3)
	//   change = current - target
	//   temp   = (velocity + omega * change) * dt
	//   velocity = (velocity - omega * temp) * exp
	//   out      = target + (change + temp) * exp
	struct SpringValue
	{
		float value{ 0.0f };
		float velocity{ 0.0f };

		void Reset(float v = 0.0f) noexcept
		{
			value = v;
			velocity = 0.0f;
		}

		// Advances one step and returns the new value. `dt` is clamped so a
		// hitch (loading screen, alt-tab) cannot launch the spring.
		float Update(float target, float smoothTime, float dt) noexcept
		{
			constexpr float maxDt = 0.1f;
			dt = std::clamp(dt, 0.0f, maxDt);

			// A zero smooth time means "snap", which also avoids dividing by 0.
			if (smoothTime <= 0.0f)
			{
				value = target;
				velocity = 0.0f;
				return value;
			}

			const float omega = 2.0f / smoothTime;
			const float x = omega * dt;
			const float exp = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);

			const float change = value - target;
			const float temp = (velocity + omega * change) * dt;
			velocity = (velocity - omega * temp) * exp;
			value = target + (change + temp) * exp;

			return value;
		}
	};

	// A 2D offset driven by two springs. Angles in radians.
	struct SpringOffset
	{
		SpringValue yaw;
		SpringValue pitch;

		void Reset() noexcept
		{
			yaw.Reset();
			pitch.Reset();
		}

		// `lagSeconds` scales how far the layer trails the camera. Larger means
		// the layer feels heavier and more distant.
		void Update(float cameraYaw, float cameraPitch, float lagSeconds, float dt) noexcept
		{
			yaw.Update(cameraYaw, lagSeconds, dt);
			pitch.Update(cameraPitch, lagSeconds, dt);
		}

		float Dx() const noexcept { return yaw.value; }
		float Dy() const noexcept { return pitch.value; }
	};

	// Time based one-shot impulse used for hit, fire and land kicks.
	// Returns a 0..1 envelope, so callers multiply by their own amplitude.
	struct Impulse
	{
		float timeRemaining{ 0.0f };
		float duration{ 0.0f };

		void Fire(float seconds) noexcept
		{
			// Retriggering keeps the longer of the two so rapid fire does not
			// clip a big hit.
			if (seconds > timeRemaining)
			{
				timeRemaining = seconds;
			}
			duration = std::max(duration, seconds);
		}

		void Update(float dt) noexcept
		{
			timeRemaining = std::max(0.0f, timeRemaining - dt);
			if (timeRemaining <= 0.0f)
			{
				duration = 0.0f;
			}
		}

		// Linear decay is fine for a kick; the spring downstream smooths it.
		float Envelope() const noexcept
		{
			if (duration <= 0.0f)
			{
				return 0.0f;
			}
			return timeRemaining / duration;
		}

		bool Active() const noexcept { return timeRemaining > 0.0f; }
	};

	// Motion intensity 0..1. Zero disables everything for motion sensitivity.
	struct MotionState
	{
		float intensity{ 1.0f };

		bool Enabled() const noexcept { return intensity > 0.0f; }
		float Scale(float v) const noexcept { return v * intensity; }
	};
}

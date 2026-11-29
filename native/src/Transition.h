#pragma once
#include <algorithm>
#include <cmath>

namespace ovl
{
	// A retargetable opacity transition. No game/D3D dependencies.
	struct OpacityTransition
	{
		float value{ 1.0f }, start{ 1.0f }, target{ 1.0f };
		float elapsed{ 0.0f }, duration{ 0.0f };

		void Set(float v) noexcept
		{
			value = start = target = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
			elapsed = duration = 0.0f;
		}

		void FadeTo(float v, float seconds) noexcept
		{
			v = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
			if (!std::isfinite(seconds) || seconds <= 0.0f) { Set(v); return; }
			// Repeated polling of the same target must not restart the fade.
			if (v == target) return;
			start = value; target = v; elapsed = 0.0f;
			duration = std::min(seconds, 3600.0f);
		}

		void Update(float dt) noexcept
		{
			if (duration <= 0.0f || !std::isfinite(dt) || dt <= 0.0f) return;
			elapsed = std::min(duration, elapsed + dt);
			const float t = elapsed / duration;
			value = start + (target - start) * (t * t * (3.0f - 2.0f * t));
			if (elapsed >= duration) { value = target; duration = 0.0f; }
		}
	};
}

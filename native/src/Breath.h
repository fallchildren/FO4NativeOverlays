#pragma once
#include <algorithm>
#include <cmath>

namespace ovl
{
	// Pure value state: no engine/graph calls. Movement units need game calibration.
	struct Breath
	{
		bool enabled{ false };
		float exertion{}, phase{}, film{};

		void Reset() { exertion = phase = film = 0; } // preserve Papyrus permission
		void Update(float dt, bool valid, float speed, bool sprinting)
		{
			if (!std::isfinite(dt) || dt <= 0) return;
			if (dt > 0.2f) { Reset(); return; }
			valid &= std::isfinite(speed);
			const float effort = !enabled || !valid ? 0.0f :
				(sprinting && speed > 10 ? 1.0f : std::clamp(speed / 250.0f, 0.0f, 1.0f) * 0.32f);
			const float recovery = effort > exertion ? 1.4f : 7.0f;
			exertion += (effort - exertion) * (1 - std::exp(-dt / recovery));
			phase = std::fmod(phase + dt * (0.16f + 0.42f * exertion), 1.0f);
			const float exhale = std::pow(std::max(0.0f, std::sin(phase * 6.2831853f)), 2.0f);
			const float target = enabled && valid ? (0.015f + 0.985f * exertion) * exhale : 0.0f;
			film += (target - film) * (1 - std::exp(-dt / (target > film ? 0.28f : 1.1f)));
			film = std::clamp(film, 0.0f, 1.0f);
		}
	};
}

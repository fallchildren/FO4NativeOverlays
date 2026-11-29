#pragma once
#include <algorithm>
#include <cmath>

namespace ovl
{
	struct EnvironmentLightSample
	{
		float level{};
		double timestamp{};
		bool valid{ false };
		bool Fresh(double now) const
		{
			const double age = now-timestamp;
			return valid && std::isfinite(level) && level >= 0 && std::isfinite(age) && age >= 0 && age <= 1.0;
		}
	};
	struct EnvironmentLightConfig
	{
		bool enabled{ false }, configured{ false };
		float rawDark{}, rawBright{ 1000 };
		float minGain{ .15f }, maxGain{ 1.0f }, fallbackGain{ 1.0f };
		float adaptation{ .8f };
	};
	inline float MapEnvironmentLight(float raw, const EnvironmentLightConfig& c)
	{
		const float fraction = static_cast<float>(std::clamp((double(raw)-c.rawDark)/(double(c.rawBright)-c.rawDark), 0.0, 1.0));
		return c.minGain + (c.maxGain-c.minGain)*fraction;
	}
	struct EnvironmentLightState
	{
		bool enabled{ false };
		float gain{ 1.0f }, missingSeconds{};
		void Initialize(const EnvironmentLightConfig& c)
		{ enabled = c.enabled; gain = enabled ? c.fallbackGain : 1.0f; missingSeconds = 0; }
		void Update(float dt, const EnvironmentLightSample& sample, const EnvironmentLightConfig& c)
		{
			if (!std::isfinite(dt) || dt <= 0) return;
			const bool usable = sample.valid && std::isfinite(sample.level) && sample.level >= 0;
			if (enabled && !usable) {
				missingSeconds = std::min(.5f,missingSeconds + std::min(dt,.25f));
				if (missingSeconds < .5f) return; // allow a fresh task after menu/show
			} else missingSeconds = 0;
			const float target = !enabled ? 1.0f : usable ? MapEnvironmentLight(sample.level,c) : c.fallbackGain;
			gain += (target-gain)*(1-std::exp(-std::min(dt,.25f)/c.adaptation));
		}
	};
}

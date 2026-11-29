#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace ovl
{
	using LightRGB = std::array<float, 3>;
	struct InteriorLight
	{
		LightRGB direction;
		LightRGB color;
	};
	struct InteriorLighting
	{
		LightRGB ambient{ .24f, .24f, .24f };
		std::array<InteriorLight, 2> lights{{
			{{-.75f, .5f, 1.0f}, {.85f, .74f, .59f}},
			{{ .8f, -.1f, 1.0f}, {.12f, .17f, .23f}}
		}};
	};
	struct SmoothLightColor
	{
		LightRGB value{}, target{};
		void Initialize(const LightRGB& rgb) { value = target = rgb; }
		bool Set(const LightRGB& rgb)
		{
			for (float v : rgb) if (!std::isfinite(v)) return false;
			for (int i=0; i<3; ++i) target[i] = std::clamp(rgb[i], 0.0f, 4.0f);
			return true;
		}
		void Update(float dt)
		{
			if (!std::isfinite(dt) || dt <= 0) return;
			const float blend = 1-std::exp(-std::min(dt,.25f)/.25f);
			for (int i=0; i<3; ++i) value[i] += (target[i]-value[i])*blend;
		}
	};
	struct InteriorLightingState
	{
		SmoothLightColor ambient;
		std::array<SmoothLightColor, 2> lights;
		void Initialize(const InteriorLighting& rig)
		{
			ambient.Initialize(rig.ambient);
			for (int i=0; i<2; ++i) lights[i].Initialize(rig.lights[i].color);
		}
		void Update(float dt)
		{
			ambient.Update(dt);
			for (auto& light : lights) light.Update(dt);
		}
	};
}

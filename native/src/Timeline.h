#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace ovl
{
	struct Keyframe { float time{ 0 }, value{ 1 }; bool operator==(const Keyframe&) const = default; };
	struct Timeline
	{
		bool operator==(const Timeline&) const = default;
		std::vector<Keyframe> keys;
		bool loop{ false };
		bool smooth{ true };
		float Sample(float time) const noexcept
		{
			if (keys.empty()) return 1.0f;
			if (!std::isfinite(time) || time <= keys.front().time) return keys.front().value;
			const float end = keys.back().time;
			if (loop && end > 0.0f) time = std::fmod(time, end);
			if (time >= end) return keys.back().value;
			const auto right = std::upper_bound(keys.begin(), keys.end(), time,
				[](float t, const Keyframe& key) { return t < key.time; });
			if (right == keys.begin()) return right->value;
			const auto& a = *(right - 1);
			const auto& b = *right;
			float t = (time - a.time) / (b.time - a.time);
			if (smooth) t = t * t * (3.0f - 2.0f * t);
			return a.value + (b.value - a.value) * t;
		}
	};
}

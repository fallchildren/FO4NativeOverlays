#pragma once
#include <cmath>

namespace ovl
{
	// Three attempts, two seconds apart; explicit reload resets the policy.
	struct LoadRetry
	{
		unsigned attempts{ 0 };
		double nextAttempt{ 0.0 };
		bool Due(double now) const noexcept
		{
			return attempts < 3 && std::isfinite(now) && now >= nextAttempt;
		}
		void Failed(double now) noexcept { ++attempts; nextAttempt = now + 2.0; }
		bool Exhausted() const noexcept { return attempts >= 3; }
	};
}

#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <chrono>

namespace ovl
{
// Bounded recent samples, with a lifetime count. Quantiles computed only when
// diagnostics are queried, not on each rendered frame.
class MetricWindow
{
  public:
	static constexpr std::size_t kCapacity = 256;
	void Add(double ms) noexcept
	{
		if (!std::isfinite(ms) || ms < 0)
			return;
		_samples[_count % kCapacity] = ms;
		++_count;
	}
	struct Summary
	{
		std::uint64_t total{};
		std::size_t recent{};
		double last{}, mean{}, p95{}, max{};
	};
	Summary Get() const
	{
		Summary s;
		s.total = _count;
		s.recent = static_cast<std::size_t>(std::min<std::uint64_t>(_count, kCapacity));
		if (!s.recent)
			return s;
		s.last = _samples[(_count - 1) % kCapacity];
		auto copy = _samples;
		for (std::size_t i = 0; i < s.recent; ++i)
			s.mean += copy[i] / s.recent;
		std::sort(copy.begin(), copy.begin() + s.recent);
		s.max = copy[s.recent - 1];
		s.p95 = copy[static_cast<std::size_t>(std::ceil(s.recent * .95)) - 1];
		return s;
	}

  private:
	std::array<double, kCapacity> _samples{};
	std::uint64_t _count{};
};
class MetricScope
{
	using Clock = std::chrono::steady_clock;
	MetricWindow *_window;
	Clock::time_point _start{};

  public:
	MetricScope(MetricWindow *window, bool enabled = true) : _window(enabled ? window : nullptr)
	{
		if (_window)
			_start = Clock::now();
	}
	MetricScope(const MetricScope &) = delete;
	MetricScope &operator=(const MetricScope &) = delete;
	~MetricScope()
	{
		if (_window)
			_window->Add(std::chrono::duration<double, std::milli>(Clock::now() - _start).count());
	}
};
} // namespace ovl

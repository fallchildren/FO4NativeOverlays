#pragma once
#include "MetricWindow.h"
#include <d3d11.h>
#include <wrl/client.h>

namespace ovl
{
// Render-thread-only D3D operations; owner serializes access and exposes cached
// results only. No Flush, waits, event queries or spinning. Eight pending frames
// saturate by dropping measurements, never by delaying rendering.
class GpuProfiler
{
	using Query = Microsoft::WRL::ComPtr<ID3D11Query>;
	struct Slot
	{
		Query disjoint;
		std::array<Query, 10> stamps;
		bool pending{};
		unsigned copies{};
	};

  public:
	GpuProfiler() = default;
	GpuProfiler(const GpuProfiler &) = delete;
	GpuProfiler &operator=(const GpuProfiler &) = delete;
	static constexpr unsigned kSlots = 8, kCopies = 4;
	MetricWindow dry, wet, copy;
	std::uint64_t dropped{}, invalid{}, failures{}, epoch{};
	HRESULT lastError = S_OK;
	void SetEnabled(bool enabled)
	{
		if (enabled)
			ResetDevice();
		else
		{
			_slots = {};
			_active = -1;
			_next = 0;
		}
		_enabled = enabled;
	}
	bool Enabled() const noexcept { return _enabled; }
	bool Available() const noexcept { return _initialized && !_unsupported; }
	void ResetDevice()
	{
		_slots = {};
		_active = -1;
		_next = 0;
		_unsupported = false;
		_initialized = false;
		dry = {};
		wet = {};
		copy = {};
		dropped = invalid = failures = 0;
		lastError = S_OK;
		++epoch;
	}
	void Begin(ID3D11Device *device, ID3D11DeviceContext *context)
	{
		if (!_enabled || _unsupported)
			return;
		Poll(context);
		if (_unsupported)
			return;
		auto &slot = _slots[_next];
		if (slot.pending)
		{
			++dropped;
			return;
		}
		if (!slot.disjoint)
		{
			D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
			HRESULT hr = device->CreateQuery(&desc, &slot.disjoint);
			if (SUCCEEDED(hr))
				for (auto &q : slot.stamps)
				{
					desc.Query = D3D11_QUERY_TIMESTAMP;
					hr = device->CreateQuery(&desc, &q);
					if (FAILED(hr))
						break;
				}
			if (FAILED(hr))
			{
				Fail(hr);
				return;
			}
		}
		_initialized = true;
		_active = static_cast<int>(_next);
		_next = (_next + 1) % kSlots;
		slot.copies = 0;
		context->Begin(slot.disjoint.Get());
		context->End(slot.stamps[0].Get());
	}
	void BeginCopy(ID3D11DeviceContext *context)
	{
		if (_active < 0)
			return;
		auto &s = _slots[_active];
		if (s.copies < kCopies)
			context->End(s.stamps[2 + s.copies * 2].Get());
	}
	void EndCopy(ID3D11DeviceContext *context)
	{
		if (_active < 0)
			return;
		auto &s = _slots[_active];
		if (s.copies < kCopies)
		{
			context->End(s.stamps[3 + s.copies * 2].Get());
			++s.copies;
		}
	}
	void End(ID3D11DeviceContext *context)
	{
		if (_active < 0)
			return;
		auto &s = _slots[_active];
		context->End(s.stamps[1].Get());
		context->End(s.disjoint.Get());
		s.pending = true;
		_active = -1;
	}
	// Scope keeps the disjoint query balanced on C++ exception/early returns.
	struct Scope
	{
		GpuProfiler &profiler;
		ID3D11DeviceContext *context;
		Scope(GpuProfiler &owner, ID3D11DeviceContext *ctx) : profiler(owner), context(ctx) {}
		Scope(const Scope &) = delete;
		Scope &operator=(const Scope &) = delete;
		~Scope() { profiler.End(context); }
	};

  private:
	void Fail(HRESULT hr)
	{
		lastError = hr;
		++failures;
		_unsupported = true;
	}
	void Poll(ID3D11DeviceContext *c)
	{
		for (unsigned n = 0; n < kSlots; ++n)
		{
			auto &s = _slots[(_next + n) % kSlots];
			if (!s.pending)
				continue;
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
			HRESULT hr = c->GetData(s.disjoint.Get(), &d, sizeof(d), D3D11_ASYNC_GETDATA_DONOTFLUSH);
			if (hr == S_FALSE)
				continue;
			if (FAILED(hr))
			{
				Fail(hr);
				return;
			}
			if (d.Disjoint || !d.Frequency)
			{
				++invalid;
				s.pending = false;
				continue;
			}
			std::array<UINT64, 10> times{};
			bool ready = true;
			for (unsigned i = 0; i < 2 + s.copies * 2; ++i)
			{
				hr = c->GetData(s.stamps[i].Get(), &times[i], sizeof(UINT64), D3D11_ASYNC_GETDATA_DONOTFLUSH);
				if (hr == S_FALSE)
				{
					ready = false;
					break;
				}
				if (FAILED(hr))
				{
					Fail(hr);
					return;
				}
			}
			if (!ready)
				continue;
			bool valid = times[1] >= times[0];
			double copyMs = 0;
			for (unsigned i = 0; i < s.copies; ++i)
			{
				const auto start = times[2 + i * 2], end = times[3 + i * 2];
				if (end < start || start < times[0] || end > times[1])
					valid = false;
				else
					copyMs += double(end - start) * 1000.0 / d.Frequency;
			}
			if (valid)
			{
				(s.copies ? wet : dry).Add(double(times[1] - times[0]) * 1000.0 / d.Frequency);
				if (s.copies)
					copy.Add(copyMs);
			}
			else
				++invalid;
			s.pending = false;
		}
	}
	std::array<Slot, kSlots> _slots{};
	unsigned _next{};
	int _active{-1};
	bool _enabled{}, _unsupported{}, _initialized{};
};
} // namespace ovl

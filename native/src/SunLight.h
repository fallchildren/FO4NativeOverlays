#pragma once
#include <cmath>
#include <cstddef>
#include <limits>

namespace ovl
{
	enum class SunReadStatus { Unavailable, LayoutMismatch, SunMissingOrAmbiguous,
		MainLightMissingOrWrongType, InvalidRotation, InvalidDirection, InvalidColor, Ready };

	inline const char* SunReadStatusName(SunReadStatus status)
	{
		switch (status) {
		case SunReadStatus::LayoutMismatch: return "layout-mismatch";
		case SunReadStatus::SunMissingOrAmbiguous: return "sun-missing-or-ambiguous";
		case SunReadStatus::MainLightMissingOrWrongType: return "main-light-missing-or-wrong-type";
		case SunReadStatus::InvalidRotation: return "invalid-rotation";
		case SunReadStatus::InvalidDirection: return "invalid-direction";
		case SunReadStatus::InvalidColor: return "invalid-color";
		case SunReadStatus::Ready: return "ready";
		default: return "unavailable";
		}
	}

	// Queued raw engine snapshot, not calibrated illumination. `valid` requires
	// verified main-light identity, finite colour and a unit world ray direction.
	// Node/cloud presence and light translation are independent diagnostic context.
	struct SunLightSample
	{
		float localRotate[3][3]{}; // NiAVObject.local.rotate rows, xyz
		float worldRotate[3][3]{}; // diagnostic only; need not be a complete basis
		float worldRay[3]{};       // ray travel direction; world row0, engine-used data
		bool directionValid{};
		float local[3]{};          // light translation; NOT the visual sun position
		float world[3]{};          // world translate
		float diffuse[3]{};        // NiLight diffuse RGB
		float dimmer{};
		int skyOffset{ -1 }, sunOffset{ -1 }, nodeOffset{ -1 };
		bool layoutVerified{}, sunVerified{}, lightVerified{}, cloudVerified{}, nodeVerified{};
		SunReadStatus status{ SunReadStatus::Unavailable };
		bool localRotationValid{}, worldRotationValid{}, translateValid{}, colorValid{};
		double timestamp{};
		bool valid{};

		bool Fresh(double now) const noexcept
		{
			const double age = now - timestamp;
			return valid && std::isfinite(age) && age >= 0 && age <= 1.0;
		}
	};

	inline bool FiniteRange(const float* values, std::size_t count, float low, float high)
	{
		for (std::size_t i = 0; i < count; ++i)
			if (!std::isfinite(values[i]) || values[i] < low || values[i] > high) return false;
		return true;
	}

	// Rows must be unit length and mutually perpendicular. This accepts either
	// handedness because the engine's directional-light convention is still
	// being established; it does not certify an orientation.
	inline bool OrthonormalRows(const float m[3][3])
	{
		float lengths[3]{};
		for (int r = 0; r < 3; ++r) {
			if (!FiniteRange(m[r], 3, -1.01f, 1.01f)) return false;
			lengths[r] = std::sqrt(m[r][0]*m[r][0] + m[r][1]*m[r][1] + m[r][2]*m[r][2]);
			if (!std::isfinite(lengths[r]) || std::abs(lengths[r] - 1.0f) > .02f) return false;
		}
		for (int a = 0; a < 3; ++a)
			for (int b = a + 1; b < 3; ++b) {
				const float dot = m[a][0]*m[b][0] + m[a][1]*m[b][1] + m[a][2]*m[b][2];
				if (!std::isfinite(dot) || std::abs(dot) > .02f) return false;
			}
		return true;
	}

	inline bool UnitLightVector(const float input[3], float output[3])
	{
		if (!FiniteRange(input,3,-1.02f,1.02f)) return false;
		const float length=std::sqrt(input[0]*input[0]+input[1]*input[1]+input[2]*input[2]);
		if (!std::isfinite(length) || std::abs(length-1.f)>.02f) return false;
		for(int i=0;i<3;++i)output[i]=input[i]/length;
		return true;
	}

	inline bool Normalize3(const float in[3], float out[3], float minimumLength = .0001f)
	{
		if (!FiniteRange(in, 3, -std::numeric_limits<float>::max(), std::numeric_limits<float>::max())) return false;
		const float length = std::sqrt(in[0]*in[0] + in[1]*in[1] + in[2]*in[2]);
		if (!std::isfinite(length) || length < minimumLength) return false;
		for (int i = 0; i < 3; ++i) out[i] = in[i] / length;
		return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
	}
}

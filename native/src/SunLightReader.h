#pragma once
#include "SunLight.h"
#include <cstdint>

namespace ovl
{
	struct SunVtables { std::uintptr_t sun{}, light{}, billboard{}; };

	// Portable core shared by the real queued reader and synthetic memory tests.
	// Read must copy only accessible bytes and return false on failure. This is
	// not lifetime protection; engine use still needs the game queue and SEH.
	template<class Read>
	SunLightSample ReadSunLightMemory(Read&& read, const void* sky, SunVtables types,
		double now, bool layoutVerified)
	{
		SunLightSample out{};
		out.timestamp = now;
		out.layoutVerified = layoutVerified;
		if (!layoutVerified) { out.status = SunReadStatus::LayoutMismatch; return out; }
		if (!sky || !types.sun || !types.light || !types.billboard) return out;
		const auto matches = [&](const void* object, std::uintptr_t wanted) {
			std::uintptr_t vtable{};
			return object && read(object, 0, &vtable, sizeof(vtable)) && vtable == wanted;
		};
		// Sky's field layout remains a research input. Discover a unique Sun,
		// bounded by the declared containing size; never retain engine pointers.
		void* sun = nullptr;
		int matchesFound = 0;
		for (std::size_t offset = 0; offset + sizeof(void*) <= 0x480; offset += sizeof(void*)) {
			void* candidate = nullptr;
			if (!read(sky, offset, &candidate, sizeof(candidate)) || !matches(candidate, types.sun)) continue;
			++matchesFound; sun = candidate; out.skyOffset = static_cast<int>(offset);
		}
		if (matchesFound != 1) {
			out.skyOffset = -1; out.status = SunReadStatus::SunMissingOrAmbiguous; return out;
		}
		out.sunVerified = true;
		const auto field = [&](std::size_t offset, std::uintptr_t wanted) -> void* {
			void* object = nullptr;
			return read(sun, offset, &object, sizeof(object)) && matches(object, wanted) ? object : nullptr;
		};
		// Distinct ROLES, not a unique type search: both fields normally contain
		// NiDirectionalLights. Offsets are guarded against 1.11.240 constructor
		// instructions in the engine wrapper before entering this core.
		void* light = field(0x38, types.light);
		out.lightVerified = light != nullptr;
		out.cloudVerified = field(0x40, types.light) != nullptr;
		out.nodeVerified = field(0x10, types.billboard) != nullptr; // optional visual base node
		if (out.nodeVerified) out.nodeOffset = 0x10;
		if (!light) { out.status = SunReadStatus::MainLightMissingOrWrongType; return out; }
		out.sunOffset = 0x38;
		const auto rotation = [&](std::size_t offset, float rows[3][3]) {
			for (int r = 0; r < 3; ++r) {
				float padded[4]{};
				if (!read(light, offset + r * sizeof(padded), padded, sizeof(padded))) return false;
				for (int c = 0; c < 3; ++c) rows[r][c] = padded[c];
			}
			return OrthonormalRows(rows);
		};
		out.localRotationValid = rotation(0x30, out.localRotate);
		out.worldRotationValid = rotation(0x70, out.worldRotate);
		// NiDirectionalLight::UpdateWorldData (REL 2270734) copies these three
		// floats to its world direction (+0x170). Only this vector must be unit;
		// the other rows can remain identity, as observed in both gameplay captures.
		float ray[3]{};
		out.directionValid = read(light,0x70,ray,sizeof(ray)) && UnitLightVector(ray,out.worldRay);
		out.translateValid = read(light, 0x60, out.local, sizeof(out.local)) &&
			read(light, 0xA0, out.world, sizeof(out.world)) &&
			FiniteRange(out.local, 3, -1e7f, 1e7f) && FiniteRange(out.world, 3, -1e7f, 1e7f);
		out.colorValid = read(light, 0x12C, out.diffuse, sizeof(out.diffuse)) &&
			read(light, 0x144, &out.dimmer, sizeof(out.dimmer)) &&
			FiniteRange(out.diffuse, 3, 0, 16) && std::isfinite(out.dimmer) && out.dimmer >= 0 && out.dimmer <= 8;
		if (!out.directionValid) out.status = SunReadStatus::InvalidDirection;
		else if (!out.colorValid) out.status = SunReadStatus::InvalidColor;
		else { out.status = SunReadStatus::Ready; out.valid = true; }
		return out;
	}
}

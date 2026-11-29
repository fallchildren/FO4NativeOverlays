// Shader effects available for testing.
//
// Indices must stay in step with the FX_* defines in shaders/layer.hlsl. The
// two lists are duplicated rather than shared because the shader is compiled at
// runtime from a file the author can edit; generating it from this list would
// take that away.

#pragma once

namespace ovl
{
	struct EffectInfo
	{
		int index;
		const char* name;
	};

	inline constexpr EffectInfo kEffects[] = {
		{ 0, "none" },
		{ 1, "ripple" },
		{ 2, "scanline" },
		{ 3, "vignette" },
		{ 4, "chromatic" },
		{ 5, "heathaze" },
		{ 6, "cracks" },
		{ 7, "nightvision" },
	};

	inline constexpr int kEffectCount = static_cast<int>(sizeof(kEffects) / sizeof(kEffects[0]));
}

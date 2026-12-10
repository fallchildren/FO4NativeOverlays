#pragma once
// DDS preparation and resource lifetime policy without engine or D3D dependencies.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>
#include "DirectionalVisibility.h"

namespace ovl
{
struct DDSInfo
{
	std::uint32_t width{}, height{}, mips{};
	std::uint64_t gpuBytes{};
	bool directionalAtlas{};
	bool heightAtlas{};
};
inline bool InspectDDS(const std::vector<std::uint8_t> &data, DDSInfo &info, std::string &error)
{
	info = {};
	auto fail = [&](const char *reason)
	{
		error = reason;
		return false;
	};
	auto u32 = [&](std::size_t offset)
	{
		std::uint32_t v{};
		std::memcpy(&v, data.data() + offset, 4);
		return v;
	};
	if (data.size() < 128 || u32(0) != 0x20534444 || u32(4) != 124 || u32(76) != 32)
		return fail("invalid DDS header");
	const auto height = u32(12), width = u32(16), count = std::max(1u, u32(28));
	if (!width || !height || width > 16384 || height > 16384 || u32(24) > 1 || (u32(112) & 0x20fe00))
		return fail("only bounded 2D DDS textures are supported");
	unsigned maxMips = 1;
	for (auto extent = std::max(width, height); extent > 1; extent >>= 1)
		++maxMips;
	if (count > maxMips)
		return fail("invalid DDS mip count");
	std::size_t offset = 128;
	unsigned block = 0, bits = 0;
	const auto code = u32(84);
	if (code == 0x30315844)
	{ // DX10
		if (data.size() < 148)
			return fail("truncated DDS DX10 header");
		if (u32(132) != 3 || u32(140) != 1 || (u32(136) & 4))
			return fail("DDS arrays/cubes/volumes are not overlay textures");
		offset = 148;
		switch (u32(128))
		{
		case 71:
		case 72:
		case 80:
		case 81:
			block = 8;
			break;
		case 74:
		case 75:
		case 77:
		case 78:
		case 83:
		case 84:
		case 95:
		case 96:
		case 98:
		case 99:
			block = 16;
			break;
		case 28:
		case 29:
		case 87:
		case 88:
		case 91:
		case 93:
			bits = 32;
			break;
		case 10:
		case 11:
			bits = 64;
			break;
		case 49:
		case 56:
			bits = 16;
			break;
		case 61:
			bits = 8;
			break;
		default:
			return fail("unsupported DDS DXGI format");
		}
	}
	else if (u32(80) & 4)
	{
		switch (code)
		{
		case 0x31545844:
		case 0x31495441:
		case 0x55344342:
		case 0x53344342:
			block = 8;
			break;
		case 0x32545844:
		case 0x33545844:
		case 0x34545844:
		case 0x35545844:
		case 0x32495441:
		case 0x55354342:
		case 0x53354342:
			block = 16;
			break;
		case 36:
		case 113:
			bits = 64;
			break;
		case 111:
			bits = 16;
			break;
		case 112:
			bits = 32;
			break;
		case 114:
			bits = 32;
			break;
		case 115:
			bits = 64;
			break;
		case 116:
			bits = 128;
			break;
		default:
			return fail("unsupported DDS FourCC");
		}
	}
	else
	{
		bits = u32(88);
		if (bits != 8 && bits != 16 && bits != 32)
			return fail("unsupported DDS pixel width");
	}
	std::uint64_t bytes = 0;
	for (unsigned mip = 0, w = width, h = height; mip < count;
		 ++mip, w = std::max(1u, w / 2), h = std::max(1u, h / 2))
		bytes += block ? std::uint64_t((w + 3) / 4) * ((h + 3) / 4) * block
					   : std::uint64_t((std::uint64_t(w) * bits + 7) / 8) * h;
	if (bytes > 256ull * 1024 * 1024 || bytes > data.size() - offset)
		return fail("truncated or oversized DDS payload");
	const bool directional=u32(32)==kDirectionalAtlasMagic;
	const bool heightAtlas=directional && u32(36)==2;
	if(directional && (!(heightAtlas?HeightAtlasHeaderValid(data,width,height,count):DirectionalAtlasHeaderValid(data,width,height,count)) || data.size()!=offset+bytes))
		return fail("invalid directional visibility material atlas");
	info = {width, height, count, bytes, directional, heightAtlas};
	error.clear();
	return true;
}

// Shared by runtime and host tests: never expose half a helmet/material set.
template <class Layers> bool CommitPreparedTextures(Layers &layers)
{
	if (layers.empty() || !std::all_of(layers.begin(), layers.end(), [](const auto &l) { return l.loaded; }))
		return false;
	for (auto &l : layers)
		if (l.stagedTexture)
		{
			l.texture = std::move(l.stagedTexture);
			l.normalMap = std::move(l.stagedNormal);
			l.materialMap = std::move(l.stagedMaterial);
			l.flowMap = std::move(l.stagedFlow);
			l.flowMask = std::move(l.stagedFlowMask);
		}
	return true;
}

// Under pressure reclaim only deliberately hidden committed owners. A camera
// predicate or menu hiding an otherwise visible instance is not permission to
// discard it. Zero opacity at the start of a fade-in is not hidden either.
inline bool ExplicitlyHiddenTextureOwner(bool visible, float opacity, float target) noexcept
{
	return !visible || (opacity == 0.f && target == 0.f);
}

template <class Overlays, class Fits, class Reclaimed>
bool ReclaimHiddenOwnedTextures(Overlays &overlays, std::int32_t requester, Fits fits, Reclaimed reclaimed)
{
	if (fits()) return true;
	for (auto &o : overlays)
	{
		if (o.handle <= 0 || o.handle == requester || o.definitionTicket || o.reloadState != "idle" ||
			!ExplicitlyHiddenTextureOwner(o.visible, o.opacity.value, o.opacity.target))
			continue;
		bool any = false;
		for (const auto &l : o.layers)
			any |= bool(l.texture || l.normalMap || l.materialMap || l.flowMap || l.flowMask ||
				l.stagedTexture || l.stagedNormal || l.stagedMaterial || l.stagedFlow || l.stagedFlowMask);
		if (!any) continue;
		for (auto &l : o.layers)
		{
			l.texture = nullptr; l.normalMap = nullptr; l.materialMap = nullptr;
			l.flowMap = nullptr; l.flowMask = nullptr;
			l.stagedTexture = nullptr; l.stagedNormal = nullptr; l.stagedMaterial = nullptr;
			l.stagedFlow = nullptr; l.stagedFlowMask = nullptr;
			l.loaded = false;
			l.retry = {};
		}
		o.active = false;
		reclaimed(o);
		if (fits()) return true;
	}
	return false;
}

// Soft time/count/byte ceiling: one indivisible oversize upload may make
// progress, but never a second upload after any ceiling has been reached.
struct UploadBudget
{
	std::size_t count{}, bytes{};
	static constexpr std::size_t maxCount = 2, maxBytes = 8 * 1024 * 1024;
	bool Allows(std::size_t size, double milliseconds) const noexcept
	{
		return count == 0 ||
			   (count < maxCount && milliseconds < 2.0 && size <= maxBytes && bytes <= maxBytes - size);
	}
	void Used(std::size_t size) noexcept
	{
		++count;
		bytes += size;
	}
};
} // namespace ovl

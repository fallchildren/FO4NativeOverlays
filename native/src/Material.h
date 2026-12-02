#pragma once
#include <cstdint>

namespace ovl {
// Shared by native binding and the offscreen D3D fixture. Numeric DXGI values
// keep this header usable by portable tests, without Windows SDK headers.
// Quad.params.w: 0 = R only; 1 = RG; 3 = RGBA (R roughness, G specular weight,
// B metallic, A ambient visibility). This is storage detection, not an opt-in.
inline constexpr unsigned MaterialChannelLayout(std::uint32_t format) noexcept {
    switch (format) {
    case 2:  // R32G32B32A32_FLOAT
    case 10: // R16G16B16A16_FLOAT
    case 11: // R16G16B16A16_UNORM
    case 24: // R10G10B10A2_UNORM (low precision AO; prefer RGBA8 or BC7)
    case 28: // R8G8B8A8_UNORM
    case 74: // BC2_UNORM
    case 77: // BC3_UNORM
    case 87: // B8G8R8A8_UNORM
    case 98: // BC7_UNORM
        return 3;
    case 6:  // R32G32B32_FLOAT
    case 16: // R32G32_FLOAT
    case 26: // R11G11B10_FLOAT
    case 34: // R16G16_FLOAT
    case 35: // R16G16_UNORM
    case 49: // R8G8_UNORM
    case 71: // BC1_UNORM (no continuous alpha for AO)
    case 83: // BC5_UNORM
    case 88: // B8G8R8X8_UNORM
        return 1;
    default: // single channel, signed, sRGB, integer, typeless or unsupported
        return 0;
    }
}
} // namespace ovl

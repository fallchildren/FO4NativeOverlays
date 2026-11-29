#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace ovl {
// Fallout 4 1.11.240: SetCurrentRenderTarget (REL 2277188), RVA
// 0x1839be2 reads [manager + logical*4 + 0xdf4]. Do not use the bundled
// CommonLib member's offset (0xdc4); it disagrees with this executable.
inline constexpr std::size_t kEngineTargetMapOffset = 0xdf4;
inline constexpr unsigned kEngineLogicalTargetCount = 100;
inline constexpr unsigned kEnginePhysicalTargetCount = 101;
inline constexpr std::uint32_t kInvalidEngineTarget = UINT32_MAX;
inline std::uint32_t ReadEngineTargetIndex(std::span<const std::byte> manager, unsigned logical) {
    if (logical >= kEngineLogicalTargetCount ||
        manager.size() < kEngineTargetMapOffset + (logical + 1) * sizeof(std::uint32_t))
        return kInvalidEngineTarget;
    std::uint32_t physical{};
    std::memcpy(&physical, manager.data() + kEngineTargetMapOffset + logical * sizeof(physical), sizeof(physical));
    return physical < kEnginePhysicalTargetCount ? physical : kInvalidEngineTarget;
}
}

#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
namespace ovl {
// Positive readable-region bounds only. Reset for EVERY capture. This does not
// own memory or establish lifetime; writes/lock acquisition must query freshly.
struct ReadRegionCache {
    struct Region {std::uintptr_t begin{},end{};};
    std::array<Region,32> entries{};unsigned next{};
    bool active{};std::uint32_t reads{},queries{},hits{};
    void Reset(bool enabled) noexcept {entries={};next=reads=queries=hits=0;active=enabled;}
    bool Contains(std::uintptr_t address,std::size_t size) const noexcept {
        if(!size||address>UINTPTR_MAX-size)return false;
        for(const auto& r:entries)if(r.end>r.begin&&address>=r.begin&&address+size<=r.end)return true;
        return false;
    }
    void Remember(std::uintptr_t begin,std::size_t size) noexcept {
        if(!size||begin>UINTPTR_MAX-size)return;
        entries[next++%entries.size()]={begin,begin+size};
    }
};
}

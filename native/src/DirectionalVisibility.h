#pragma once
#include "ShaderConstants.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ovl {
// Material-atlas ABI 1. Original RGBA material mips occupy the top rectangle;
// a compact geometric visibility field occupies mip-zero's lower rectangle.
// This shares t2; the scene/glass t3 input and all constant-buffer sizes survive.
inline constexpr std::uint32_t kDirectionalAtlasMagic=0x54415644; // "DVAT"
struct DirectionalVisibility {
    bool enabled{};
    float roi[4]{0,0,1,1};
    bool heightShadow{};
    float sourceSizeMetres[2]{1,1};
    float heightRangeMetres{.06f}, traceDistanceMetres{.032f};
};
inline bool DirectionalVisibilityROIValid(const float (&roi)[4]) noexcept {
    return std::all_of(roi,roi+4,[](float x){return std::isfinite(x)&&x>=0&&x<=1;}) && roi[0]<roi[2] && roi[1]<roi[3];
}
inline bool DirectionalAtlasHeaderValid(const std::vector<std::uint8_t>& data,
    std::uint32_t width,std::uint32_t height,std::uint32_t mips) noexcept {
    if(data.size()<148)return false;
    const auto word=[&](std::size_t at){std::uint32_t x;std::memcpy(&x,data.data()+at,4);return x;};
    unsigned full=1;for(auto extent=std::max(width,height);extent>1;extent>>=1)++full;
    return word(32)==kDirectionalAtlasMagic && word(36)==1 &&
        word(40)==width && word(44)*2ull==height && width>=2080 && word(44)>=1184 &&
        word(48)==256 && word(52)==144 && word(56)==2 && word(60)==64 && word(64)==8 &&
        word(68)==2080 && word(72)==1184 && word(84)==0x30315844 && word(128)==28 &&
        mips==full;
}
// ABI 2 is a source-aligned RG UNORM16 height / B validity field, not intervals.
inline bool HeightAtlasHeaderValid(const std::vector<std::uint8_t>& data,
    std::uint32_t width,std::uint32_t height,std::uint32_t mips) noexcept {
    if(data.size()<148)return false;
    const auto word=[&](std::size_t at){std::uint32_t x;std::memcpy(&x,data.data()+at,4);return x;};
    unsigned full=1;for(auto extent=std::max(width,height);extent>1;extent>>=1)++full;
    return word(32)==kDirectionalAtlasMagic && word(36)==2 && word(40)==width &&
        word(44)*2ull==height && word(44)>0 && word(48)==16 && word(52)==8 &&
        word(56)==0 && word(60)==0 && word(64)==0 && word(68)==0 && word(72)==0 &&
        word(84)==0x30315844 && word(128)==28 && mips==full;
}
inline bool DirectionalAtlasBindingValid(bool tagged,bool requested) noexcept {return tagged==requested;}
inline bool MaterialAtlasBindingValid(bool tagged,bool height,bool requested,bool requestedHeight) noexcept {
    return tagged==requested && (!tagged || height==requestedHeight);
}
inline void ConfigureDirectionalVisibility(ShaderQuadConstants& q,const DirectionalVisibility& visibility) noexcept {
    if(!visibility.enabled || q.surface[0]<.5f || q.surface[3]<.5f || q.glass[0]>.5f || q.params[3]!=3.f)return;
    if(visibility.heightShadow) {
        q.params[3]=11.f; // RGBA bits plus height-atlas bit 3, not interval bit 2.
        q.keyDirection[3]=visibility.sourceSizeMetres[0];q.fillDirection[3]=visibility.sourceSizeMetres[1];
        q.keyColor[3]=visibility.heightRangeMetres;q.fillColor[3]=visibility.traceDistanceMetres;
        return;
    }
    q.params[3]=7.f; // RGBA layout bits 0/1 plus atlas bit 2; old 0/1/3 stay exact.
    q.keyDirection[3]=visibility.roi[0];q.fillDirection[3]=visibility.roi[1];
    q.keyColor[3]=visibility.roi[2];q.fillColor[3]=visibility.roi[3];
}
} // namespace ovl

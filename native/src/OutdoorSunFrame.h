#pragma once
#include "DirectionalLighting.h"
#include <array>
#include <cstdint>

namespace ovl {
struct OutdoorSunFrame {
    std::uint32_t frame{};
    std::uintptr_t scene{}, camera{}, sun{};
    LightVector eye{};
    std::array<LightVector,3> rows{};
    bool operator==(const OutdoorSunFrame&) const = default;
    bool Valid() const noexcept {
        return scene && camera && sun && FiniteRange(eye.data(),3,-1e7f,1e7f) &&
            FiniteRange(rows[0].data(),3,-1.01f,1.01f) && FiniteRange(rows[1].data(),3,-1.01f,1.01f) &&
            FiniteRange(rows[2].data(),3,-1.01f,1.01f);
    }
};

// One verified stock sun draw may supply one matching compositor draw.
// A second source in the frame is ambiguous, even if its identity agrees.
class OutdoorSunLatch {
public:
    bool Begin(const OutdoorSunFrame& key) noexcept {
        Discard();
        if(!key.Valid() || (_observed && key.frame==_key.frame))return false;
        _key=key;_observed=true;_accept=true;return true;
    }
    void Publish() noexcept {if(_accept){_ready=true;_accept=false;}}
    void Discard() noexcept {_accept=false;_ready=false;}
    bool Take(const OutdoorSunFrame& key) noexcept {
        const bool match=_ready && _key==key;
        Discard();return match;
    }
private:
    OutdoorSunFrame _key{};
    bool _observed{},_accept{},_ready{};
};

// Eye is very close to the fitted frustum edge. Sample just ahead, but
// never clamp outside the cascade (the shader also guards the PCF footprint).
inline bool ProjectOutdoorSunAnchor(const OutdoorSunFrame& key,const float (&matrix)[4][4],
    LightVector& projected,float rightOffset=0.f) noexcept {
    if(!key.Valid() || !std::isfinite(matrix[3][3]) || std::abs(matrix[3][3]-1.f)>1e-4f)return false;
    for(unsigned i=0;i<3;++i)if(!std::isfinite(matrix[i][3]) || std::abs(matrix[i][3])>1e-6f)return false;
    LightVector value{};
    for(unsigned j=0;j<3;++j) {
        double p=matrix[3][j];
        for(unsigned i=0;i<3;++i)p+=(double(key.eye[i])+12.0*key.rows[0][i]+rightOffset*key.rows[2][i])*matrix[i][j];
        value[j]=float(p);
    }
    if(!FiniteRange(value.data(),3,0.f,1.f))return false;
    projected=value;return true;
}

// Keep center at index zero for compatibility with the scalar shader. A
// side crossing the cascade boundary disables the span, not just one half.
using OutdoorSunProbes=std::array<LightVector,3>;
inline bool ProjectOutdoorSunProbes(const OutdoorSunFrame& key,const float (&matrix)[4][4],
    OutdoorSunProbes& points) noexcept {
    constexpr float halfSpan=11.f;
    if(!ProjectOutdoorSunAnchor(key,matrix,points[0]))return false;
    if(!ProjectOutdoorSunAnchor(key,matrix,points[1],-halfSpan) ||
        !ProjectOutdoorSunAnchor(key,matrix,points[2],halfSpan))points[1]=points[2]=points[0];
    return true;
}
} // namespace ovl

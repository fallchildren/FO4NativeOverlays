#pragma once
#include "EngineLighting.h"
#include <array>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <string_view>
#include <thread>

namespace ovl {
// Development-only views. Production material ABI 3 and both CB sizes stay fixed.
inline constexpr std::array<std::string_view,15> kMaterialDiagnosticModes{
    "normal","normals","roughness","specular-weight","metallic","visibility",
    "ambient","direct","specular","diffuse","environment-raw","environment-illumination",
    "environment-fresnel","environment-occlusion","environment-final"};
inline constexpr std::array<std::string_view,8> kMaterialDiagnosticSources{
    "all","engine","authored","sun","local-0","local-1","local-2","local-3"};
struct MaterialDiagnosticControl {
    bool enabled{},flatNormals{},neutralAlbedo{},unoccluded{},neutralActorGain{},logLights{true},directionalVisibilityOff{},sceneReflectionOff{},directSpecularOff{};
    unsigned mode{},source{};
    float exposureStops{};
    std::array<char,129> owner{};
    bool Matches(std::string_view value) const noexcept {return enabled && value==owner.data();}
    bool operator==(const MaterialDiagnosticControl&) const = default;
};
enum class MaterialDiagnosticStatus { Missing,Ready,Invalid,ReadFailed };
inline const char* MaterialDiagnosticStatusName(MaterialDiagnosticStatus status) noexcept {
    switch(status) {
    case MaterialDiagnosticStatus::Missing:return "missing (normal shading)";
    case MaterialDiagnosticStatus::Ready:return "ready";
    case MaterialDiagnosticStatus::Invalid:return "invalid (normal shading)";
    default:return "read-failed (normal shading)";
    }
}
inline bool MaterialSceneRequested(const MaterialDiagnosticControl& c,std::string_view owner) noexcept {
    if(!c.Matches(owner))return true;
    return (c.source==0 || c.source==1) && (c.mode==0 || c.mode==6 || c.mode==8);
}
struct MaterialDiagnosticSnapshot {
    MaterialDiagnosticControl control;
    MaterialDiagnosticStatus status{MaterialDiagnosticStatus::Missing};
    std::uint64_t revision{};
};
bool ParseMaterialDiagnosticControl(std::string_view text,MaterialDiagnosticControl& result) noexcept;
MaterialDiagnosticSnapshot ReadMaterialDiagnosticFile(const std::filesystem::path& path) noexcept;
// Only the small, fixed-size snapshot crosses into rendering. Filesystem reads
// and JSON parsing happen on this CPU-only worker, never on the render thread.
class MaterialDiagnosticWatcher {
public:
    ~MaterialDiagnosticWatcher(){Stop();}
    bool Start(std::filesystem::path path) noexcept;
    void Stop() noexcept;
    MaterialDiagnosticSnapshot Snapshot() const noexcept;
private:
    void Run() noexcept;
    mutable std::mutex _mutex;
    std::condition_variable _wake;
    std::thread _thread;
    std::filesystem::path _path;
    bool _stop{};
    MaterialDiagnosticSnapshot _snapshot;
};
inline void ApplyMaterialDiagnosticConstants(const MaterialDiagnosticControl& control,
    std::string_view owner,const float (&manualGain)[3],ShaderQuadConstants& quad,
    ShaderEnvironmentConstants& environment) noexcept {
    if(!control.Matches(owner) || quad.surface[0]<.5f || quad.glass[0]>.5f)return;
    const unsigned flags=(control.flatNormals?1u:0u)|(control.neutralAlbedo?2u:0u)|(control.unoccluded?4u:0u)|(control.directionalVisibilityOff?8u:0u)|(control.sceneReflectionOff?128u:0u)|(control.directSpecularOff?256u:0u);
    // Reserved b1 components: mode, flags + source*16, positive exposure scale.
    // Zero/unbound means normal rendering at unity exposure.
    environment.ambientGain[1]=static_cast<float>(control.mode);
    environment.ambientGain[2]=static_cast<float>(flags+control.source*16u);
    environment.ambientGain[3]=std::exp2(control.exposureStops);
    if(control.neutralActorGain)
        for(unsigned ch=0;ch<3;++ch)quad.tint[ch]=manualGain[ch];
}
} // namespace ovl

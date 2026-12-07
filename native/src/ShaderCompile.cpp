#include "ShaderWorker.h"
#include "ShaderCache.h"
#include <d3d11shader.h>
#include <filesystem>
#include "RuntimePaths.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <chrono>
#include <fstream>

namespace ovl {
namespace {
using Clock = std::chrono::steady_clock;
double Milliseconds(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
// Fingerprint the actual loaded compiler, not just a filename or timestamp.
// Unknown/unreadable compiler identity disables caching rather than risking a
// stale hit. Paths are neither part of the record nor logged.
using CompileFunction=decltype(&D3DCompile);
std::string CompilerIdentity(CompileFunction& compile) noexcept {
    try {
        // SDK declarations may use an import thunk whose address belongs to
        // this DLL, not the compiler. Resolve and call the named SDK compiler
        // directly, then fingerprint that exact module's bytes.
        HMODULE module=GetModuleHandleW(D3DCOMPILER_DLL_W);
        if(!module)return {};
        const auto address=GetProcAddress(module,"D3DCompile");if(!address)return {};
        compile=reinterpret_cast<CompileFunction>(address);
        std::wstring path(32768,L'\0');auto count=GetModuleFileNameW(module,path.data(),static_cast<DWORD>(path.size()));
        if(!count || count>=path.size())return {};path.resize(count);
        std::ifstream in(std::filesystem::path(path),std::ios::binary|std::ios::ate);auto size=in.tellg();
        if(!in || size<=0 || size>64*1024*1024)return {};
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));in.seekg(0);
        if(!in.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size())))return {};
        return ShaderDigestHex(ShaderSHA256(bytes));
    }catch(...){return {};}
}
bool ValidCachedStage(const std::vector<std::uint8_t>& bytes,unsigned stage,const std::string& source) {
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;D3D11_SHADER_DESC desc{};
    if(FAILED(D3DReflect(bytes.data(),bytes.size(),__uuidof(ID3D11ShaderReflection),&reflection)) ||
        FAILED(reflection->GetDesc(&desc)) || ((desc.Version>>16)!=(stage?0u:1u)) ||
        ((desc.Version>>4)&15)!=5 || (desc.Version&15)!=0)return false;
    D3D11_SHADER_BUFFER_DESC cb{};
    if(stage==2 || stage==4)
        return SUCCEEDED(reflection->GetConstantBufferByName("NightVisionGlow")->GetDesc(&cb)) && cb.Size==64;
    if(source.find("#define NATIVE_OVERLAYS_GLASS_ABI 3")!=std::string::npos)
        return SUCCEEDED(reflection->GetConstantBufferByName("Quad")->GetDesc(&cb)) && cb.Size==((source.find("#define NATIVE_OVERLAYS_SCENE_VISIBILITY_ABI 1")!=std::string::npos || source.find("#define NATIVE_OVERLAYS_SCENE_VISIBILITY_ABI 2")!=std::string::npos || source.find("#define NATIVE_OVERLAYS_SCENE_VISIBILITY_ABI 3")!=std::string::npos) ? 288u : 272u);
    return true;
}
// Same basic-artwork fallback as the previous synchronous loader.
constexpr const char* kFallback = R"(
struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
cbuffer Quad : register(b0)
{
    float4 rect; float2 uvScale; float2 uvOffset; float4 tint;
};
VSOut VSMain(uint id : SV_VertexID)
{
    static const float2 corners[4] = {
        float2(0,0), float2(1,0), float2(0,1), float2(1,1)
    };
    float2 c = corners[id];
    VSOut o;
    o.pos = float4(rect.x + c.x * rect.z, rect.y + c.y * rect.w, 0, 1);
    o.uv = c * uvScale + uvOffset;
    return o;
}
Texture2D layer : register(t0);
SamplerState sample : register(s0);
float4 PSMain(VSOut i) : SV_TARGET { return layer.Sample(sample, i.uv) * tint; }
)";
} // namespace

PreparedShaders CompileOverlayShaders() {
    PreparedShaders result;
    const auto readStart = Clock::now();
    std::ifstream file(paths::shader, std::ios::binary | std::ios::ate);
    if (file) {
        const auto size = file.tellg();
        if (size < 0 || size > 1024 * 1024) {
            result.error = "shader source size outside 0..1 MiB";
            return result;
        }
        result.source.resize(static_cast<std::size_t>(size));
        file.seekg(0);
        if (!file.read(result.source.data(), static_cast<std::streamsize>(result.source.size()))) {
            result.error = "shader source read failed";
            return result;
        }
    } else {
        result.source = kFallback;
        result.fallback = true;
    }
    result.sourceMs = Milliseconds(readStart);
    const UINT flags =
#ifdef _DEBUG
        D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
        D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif
    const bool hasGlow=result.source.find("#define NATIVE_OVERLAYS_NV_GLOW_ABI 1")!=std::string::npos;
    const bool hasHalo=hasGlow && result.source.find("#define NATIVE_OVERLAYS_NV_HALATION_ABI 1")!=std::string::npos;
    const auto cacheStart=Clock::now();
    CompileFunction compile=D3DCompile;
    const auto compiler=CompilerIdentity(compile);result.cacheEnabled=!compiler.empty();
    ShaderBytecodeCache cache("Data/ShaderCache/NativeOverlays");
    result.cacheMs=Milliseconds(cacheStart);
    const bool hasArtwork=result.source.find("#define NATIVE_OVERLAYS_ARTWORK_ABI 1")!=std::string::npos;
    const std::string artworkSource=hasArtwork?"#define NATIVE_OVERLAYS_ARTWORK_ONLY 1\n"+result.source:std::string{};
    constexpr const char* entries[]{"VSMain","PSMain","NVGlowPS","NVGlowMaskPS","NVHaloPS","PSArtwork"};
    for (unsigned stage = 0; stage < 6; ++stage) {
        if((stage==2||stage==3)&&!hasGlow)continue;
        if(stage==4&&!hasHalo)continue;
        if(stage==5&&!hasArtwork)continue;
        const char* entry = entries[stage];
        auto& bytes=stage==0?result.vertex:stage==1?result.pixel:stage==2?result.glow:stage==3?result.glowMask:stage==4?result.halo:result.artwork;
        const auto& stageSource=stage==5?artworkSource:result.source;
        ShaderCacheRecipe recipe{stageSource,entry,stage?"ps_5_0":"vs_5_0",compiler,flags,
            stage==5?std::string_view{"source=layer.hlsl;macros=ARTWORK_ONLY;includes=disabled;flags2=0"}
                    :ShaderCacheRecipe{}.options};
        if(result.cacheEnabled) {
            auto lookup=Clock::now();bool rejected{};bytes=cache.Load(recipe,&rejected);
            if(!bytes.empty() && !ValidCachedStage(bytes,stage,stageSource)){bytes.clear();rejected=true;}
            result.cacheMs+=Milliseconds(lookup);
            if(!bytes.empty()){++result.cacheHits;continue;}
            if(rejected)++result.cacheRejected;
            ++result.cacheMisses;
        }
        Microsoft::WRL::ComPtr<ID3DBlob> blob, errors;
        const auto start = Clock::now();
        const auto hr = compile(stageSource.data(), stageSource.size(), "layer.hlsl",
            nullptr, nullptr, entry, stage ? "ps_5_0" : "vs_5_0", flags, 0, &blob, &errors);
        if(stage==5)result.artworkMs=Milliseconds(start);
        else if(stage==4) result.haloMs=Milliseconds(start);
        else if(stage>=2) result.glowMs+=Milliseconds(start);
        else (stage ? result.pixelMs : result.vertexMs) = Milliseconds(start);
        if (FAILED(hr)) {
            (stage==5?result.artworkError:stage==4?result.haloError:stage>=2?result.glowError:result.error) = std::string(entry) + " compile failed: " +
                (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
            if(stage==5)result.artwork.clear();
            else if(stage==4) result.halo.clear();
            else if(stage>=2) { result.glow.clear();result.glowMask.clear(); }
            return result;
        }
        const auto* begin = static_cast<const std::uint8_t*>(blob->GetBufferPointer());
        bytes.assign(begin, begin + blob->GetBufferSize());
        if(result.cacheEnabled && ValidCachedStage(bytes,stage,stageSource)) {
            auto write=Clock::now();
            if(!cache.Store(recipe,bytes))++result.cacheWriteFailures;
            result.cacheMs+=Milliseconds(write);
        }
    }
    return result;
}
} // namespace ovl

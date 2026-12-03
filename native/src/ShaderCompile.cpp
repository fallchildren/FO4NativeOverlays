#include "ShaderWorker.h"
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
    for (unsigned stage = 0; stage < 2; ++stage) {
        const char* entry = stage ? "PSMain" : "VSMain";
        Microsoft::WRL::ComPtr<ID3DBlob> blob, errors;
        const auto start = Clock::now();
        const auto hr = D3DCompile(result.source.data(), result.source.size(), "layer.hlsl",
            nullptr, nullptr, entry, stage ? "ps_5_0" : "vs_5_0", flags, 0, &blob, &errors);
        (stage ? result.pixelMs : result.vertexMs) = Milliseconds(start);
        if (FAILED(hr)) {
            result.error = std::string(entry) + " compile failed: " +
                (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
            return result;
        }
        const auto* begin = static_cast<const std::uint8_t*>(blob->GetBufferPointer());
        (stage ? result.pixel : result.vertex).assign(begin, begin + blob->GetBufferSize());
    }
    return result;
}
} // namespace ovl

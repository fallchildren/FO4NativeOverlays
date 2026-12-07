// Actual D3DCompile + optional offscreen native-shader fixture. No engine/game.
#include "../native/src/DDSTextureLoader11.h"
#include "../native/src/MaterialScene.h"
#include "../native/src/MaterialLighting.h"
#include "../native/src/Layout.h"
#include "../native/src/Material.h"
#include "../native/src/Overlay.h"
#include "../native/src/ShaderConstants.h"
#include "../native/src/DirectionalLighting.h"
#include "../native/src/EngineLighting.h"
#include "../native/src/MaterialDiagnostics.h"
#include <array>
#include <cmath>
#include <d3d11.h>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
using Quad = ovl::ShaderQuadConstants;
static unsigned W = 1280, H = 720;
void HR(HRESULT hr, const char *operation) {
  if (FAILED(hr))
    throw std::runtime_error(std::string(operation) + " HRESULT=" +
                             std::to_string(static_cast<unsigned long>(hr)));
}
std::string Read(const std::filesystem::path &p) {
  std::ifstream f(p, std::ios::binary);
  if (!f)
    throw std::runtime_error("read " + p.string());
  return {std::istreambuf_iterator<char>(f), {}};
}
ComPtr<ID3DBlob> Compile(const std::string &source, const char *entry,
                         const char *profile) {
  ComPtr<ID3DBlob> blob, error;
  const auto hr = D3DCompile(
      source.data(), source.size(), "layer.hlsl", nullptr, nullptr, entry,
      profile, D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_ENABLE_STRICTNESS, 0,
      &blob, &error);
  if (error)
    std::cerr.write(static_cast<const char *>(error->GetBufferPointer()),
                    error->GetBufferSize());
  HR(hr, entry);
  return blob;
}
float Decode(unsigned value, unsigned mantissa) {
  // IEEE binary16 uses a sign bit; R11G11B10 leaves bit 31 clear.
  const bool negative = mantissa == 10 && (value & 0x8000);
  value &= 0xffff;
  const unsigned exponent = (value >> mantissa) & 31;
  const unsigned m = value & ((1u << mantissa) - 1);
  const float magnitude =
      exponent == 0 ? std::ldexp(float(m), 1 - 15 - int(mantissa))
                    : std::ldexp(1.f + float(m) / (1u << mantissa),
                                 int(exponent) - 15);
  return negative ? -magnitude : magnitude;
}
unsigned char Encode(float value) {
  value = std::max(0.f, value);
  value = value <= .0031308f ? value * 12.92f
                             : 1.055f * std::pow(value, 1.f / 2.4f) - .055f;
  return static_cast<unsigned char>(std::clamp(value, 0.f, 1.f) * 255 + .5f);
}
#include "check_scene_visibility.h"
#include "GpuProfilingStudy.inl"
#include "NightVisionGlowStudy.inl"
#include "EngineReadValidationStudy.inl"
int main(int argc, char **argv) {
  try {
    if(CheckEngineReadValidation())return 1;
    std::cout<<std::flush;
    std::filesystem::path shaderSource="native/src/shaders/layer.hlsl";
    for(int n=1;n+1<argc;++n)if(std::string(argv[n])=="--shader")shaderSource=argv[n+1];
    const auto source = Read(shaderSource);
    const bool materialOnly=source.find("#define NATIVE_OVERLAYS_MATERIAL_ONLY 1")!=std::string::npos;
    auto vs = Compile(source, "VSMain", "vs_5_0"),
         ps = Compile(source, "PSMain", "ps_5_0");
    ComPtr<ID3DBlob> glowCode,glowMaskCode,haloCode,artworkCode,referenceCode;
    if(source.find("#define NATIVE_OVERLAYS_ARTWORK_ABI 1")!=std::string::npos) {
      artworkCode=Compile("#define NATIVE_OVERLAYS_ARTWORK_ONLY 1\n"+source,"PSArtwork","ps_5_0");
      ComPtr<ID3D11ShaderReflection> reflection;HR(D3DReflect(artworkCode->GetBufferPointer(),artworkCode->GetBufferSize(),IID_PPV_ARGS(&reflection)),"artwork reflection");
      D3D11_SHADER_DESC desc{};HR(reflection->GetDesc(&desc),"artwork stats");
      for(unsigned i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};HR(reflection->GetResourceBindingDesc(i,&b),"artwork binding");
        if((b.Type==D3D_SIT_CBUFFER&&b.BindPoint!=0)||(b.Type==D3D_SIT_TEXTURE&&b.BindPoint>=4))throw std::runtime_error("artwork specialization retained structural/NV resources");}
      D3D11_SHADER_BUFFER_DESC cb{};HR(reflection->GetConstantBufferByName("Quad")->GetDesc(&cb),"artwork Quad");if(cb.Size!=sizeof(Quad))throw std::runtime_error("artwork Quad ABI");
      std::cout<<"PASS artwork specialization: Quad288, no engine/NV/cube/emission bindings; instructions="<<desc.InstructionCount<<" temps="<<desc.TempRegisterCount;
      ComPtr<ID3D11ShaderReflection> fullReflection;HR(D3DReflect(ps->GetBufferPointer(),ps->GetBufferSize(),IID_PPV_ARGS(&fullReflection)),"structural reflection");
      D3D11_SHADER_DESC fullDesc{};HR(fullReflection->GetDesc(&fullDesc),"structural stats");
      std::cout<<" structuralInstructions="<<fullDesc.InstructionCount<<'\n';
    }
    if(source.find("#define NATIVE_OVERLAYS_NV_GLOW_ABI 1")!=std::string::npos) {
      glowCode=Compile(source,"NVGlowPS","ps_5_0");glowMaskCode=Compile(source,"NVGlowMaskPS","ps_5_0");
      if(source.find("#define NATIVE_OVERLAYS_NV_HALATION_ABI 1")!=std::string::npos)haloCode=Compile(source,"NVHaloPS","ps_5_0");
    }
    ComPtr<ID3D11ShaderReflection> reflect;
    HR(D3DReflect(ps->GetBufferPointer(), ps->GetBufferSize(),
                  __uuidof(ID3D11ShaderReflection),
                  reinterpret_cast<void **>(reflect.GetAddressOf())),
       "reflect");
    D3D11_SHADER_BUFFER_DESC cbdesc{};
    HR(reflect->GetConstantBufferByName("Quad")->GetDesc(&cbdesc), "Quad desc");
    if (cbdesc.Size != sizeof(Quad))
      throw std::runtime_error("Quad ABI size mismatch");
    const std::pair<const char *, unsigned> offsets[] = {
        {"params", 48}, {"glass", 224}, {"scene", 240}, {"wet", 256}, {"sceneVisibility", 272}};
    for (auto [name, offset] : offsets) {
      D3D11_SHADER_VARIABLE_DESC d{};
      HR(reflect->GetConstantBufferByName("Quad")
             ->GetVariableByName(name)
             ->GetDesc(&d),
         name);
      if (d.StartOffset != offset)
        throw std::runtime_error("Quad offset mismatch");
    }
    if(!materialOnly) {
    D3D11_SHADER_BUFFER_DESC envdesc{};
    HR(reflect->GetConstantBufferByName("Environment")->GetDesc(&envdesc),"Environment desc");
    if(envdesc.Size!=sizeof(ovl::ShaderEnvironmentConstants))throw std::runtime_error("Environment ABI size mismatch");
    for(auto [name,offset] : std::array<std::pair<const char*,unsigned>,2>{{{"envControl",320},{"envAmbientGain",336}}}) {
      D3D11_SHADER_VARIABLE_DESC d{};
      HR(reflect->GetConstantBufferByName("Environment")->GetVariableByName(name)->GetDesc(&d),name);
      if(d.StartOffset!=offset)throw std::runtime_error("Environment offset mismatch");
    }
    D3D11_SHADER_INPUT_BIND_DESC binding{};
    HR(reflect->GetResourceBindingDescByName("Environment",&binding),"Environment slot");
    if(binding.BindPoint!=1)throw std::runtime_error("Environment buffer slot mismatch");
    } else {
      D3D11_SHADER_INPUT_BIND_DESC absent{};
      if(SUCCEEDED(reflect->GetResourceBindingDescByName("Environment",&absent)))
        throw std::runtime_error("material-only shader still contains engine-lighting b1");
      std::cout << "PASS: material-only shader compiles out the environment buffer and response\n";
    }
    D3D11_SHADER_INPUT_BIND_DESC binding{};
    HR(reflect->GetResourceBindingDescByName("sceneColour", &binding),
       "scene slot");
    if (binding.BindPoint != 3)
      throw std::runtime_error("scene SRV slot mismatch");
    for (const char *name : {"normalMap", "materialMap"}) {
      HR(reflect->GetResourceBindingDescByName(name, &binding), name);
      if (binding.BindPoint != (std::string(name) == "normalMap" ? 1u : 2u))
        throw std::runtime_error("glass data-map SRV slot mismatch");
    }
    if (source.find("#define NATIVE_OVERLAYS_GLASS_ABI 3") == std::string::npos)
      throw std::runtime_error("missing glass ABI 3 marker");
    std::cout << "PASS: actual VS/PS D3DCompile; Quad ABI 288 bytes, scene "
                 "t3, Toadstorm droplets t1 and rivulets t2, ABI 3\n";
    if(glowCode) {
      D3D11_SHADER_BUFFER_DESC d{};
      HR(reflect->GetConstantBufferByName("NightVisionGlow")->GetDesc(&d),"NV glow buffer");
      if(d.Size!=sizeof(ovl::ShaderNightVisionGlowConstants))throw std::runtime_error("NV glow buffer ABI size mismatch");
      HR(reflect->GetResourceBindingDescByName("NightVisionGlow",&binding),"NV glow slot");
      if(binding.BindPoint!=3)throw std::runtime_error("NV glow CB slot mismatch");
      HR(reflect->GetResourceBindingDescByName("nightVisionEmission",&binding),"NV emission slot");
      if(binding.BindPoint!=5)throw std::runtime_error("NV emission SRV slot mismatch");
      std::cout<<"PASS: NV extraction/mask D3DCompile; independent b3 ABI 64 bytes, emission t5\n";
    }
    // Accepted Toadstorm maps, not the obsolete pre-Toadstorm glass fixture.
    std::filesystem::path fixtureRoot="build/toadstorm-preview";
    if(source.find("#define NATIVE_OVERLAYS_MATERIAL_ABI 3")==std::string::npos)
      throw std::runtime_error("missing material ABI 3 marker");
    bool browVisibilityStudy=false,nvGlowStudy=false;
    std::filesystem::path nvGlowAssets,referenceShader;
    bool sceneVisibilityStudy=false;
    bool compileOnly=false, materialStudy=false, directionalStudy=false, engineStudy=false, specularStudy=false, materialV2Study=false, diagnosticStudy=false, worldLightingStudy=false, viewProjectionStudy=false;
    bool useSpecularChannel=true;
    for(int n=1;n<argc;++n) {
      if(std::string(argv[n])=="--nv-glow-study")nvGlowStudy=true;
      else if(std::string(argv[n])=="--shader-reference"&&n+1<argc)referenceShader=argv[++n];
      else if(std::string(argv[n])=="--nv-glow-assets" && n+1<argc){nvGlowStudy=true;nvGlowAssets=argv[++n];}
      else if(std::string(argv[n])=="--brow-visibility-study"){browVisibilityStudy=true;engineStudy=true;worldLightingStudy=true;}
      else if(std::string(argv[n])=="--compile-only")compileOnly=true;
      else if(std::string(argv[n])=="--scene-visibility-study")sceneVisibilityStudy=true;
      else if(std::string(argv[n])=="--root" && n+1<argc)fixtureRoot=argv[++n];
      else if(std::string(argv[n])=="--shader" && n+1<argc)++n;
      else if(std::string(argv[n])=="--material-study")materialStudy=true;
      else if(std::string(argv[n])=="--directional-study")directionalStudy=true;
      else if(std::string(argv[n])=="--engine-study")engineStudy=true;
      else if(std::string(argv[n])=="--specular-study"){engineStudy=true;specularStudy=true;}
      else if(std::string(argv[n])=="--material-v2-study"){engineStudy=true;materialV2Study=true;}
      else if(std::string(argv[n])=="--lighting-diagnostics-study"){engineStudy=true;materialV2Study=true;diagnosticStudy=true;}
      else if(std::string(argv[n])=="--world-lighting-study"){engineStudy=true;materialV2Study=true;worldLightingStudy=true;}
      else if(std::string(argv[n])=="--view-projection-study"){engineStudy=true;materialV2Study=true;worldLightingStudy=true;viewProjectionStudy=true;}
      else throw std::runtime_error("expected --compile-only, --material-study, --directional-study or --root PATH");
    }
    if(sceneVisibilityStudy)return CheckSceneVisibility(vs.Get(),ps.Get(),artworkCode.Get());
    if(compileOnly)return 0;
    if(!referenceShader.empty())referenceCode=Compile(Read(referenceShader),"PSMain","ps_5_0");
    if(nvGlowStudy) {
      if(!glowCode || !glowMaskCode)throw std::runtime_error("NV glow entries missing");
      return CheckNightVisionGlow(vs.Get(),ps.Get(),glowCode.Get(),glowMaskCode.Get(),haloCode.Get(),nvGlowAssets,artworkCode.Get(),referenceCode.Get());
    }
    if(materialStudy || directionalStudy || engineStudy || specularStudy){W=2560;H=1440;}
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL level{};
    auto hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                nullptr, 0, D3D11_SDK_VERSION, &device, &level,
                                &context);
    if (FAILED(hr))
      hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr,
                             0, D3D11_SDK_VERSION, &device, &level, &context);
    HR(hr, "offscreen device");
    if(CheckGpuProfiling(device.Get(),context.Get()))return 1;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    HR(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(),
                                  nullptr, &vertex),
       "VS");
    HR(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(),
                                 nullptr, &pixel),
       "PS");
    ComPtr<ID3D11PixelShader> maskPixel;
    if(viewProjectionStudy || browVisibilityStudy) {
      auto maskCode=Compile(source+"\nfloat4 CoveragePS(VSOut i):SV_TARGET { float a=layer.Sample(sample,i.uv).a*tint.a; return a.xxxx; }\n","CoveragePS","ps_5_0");
      HR(device->CreatePixelShader(maskCode->GetBufferPointer(),maskCode->GetBufferSize(),nullptr,&maskPixel),"coverage-only PS");
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = W;
    td.Height = H;
    td.MipLevels = td.ArraySize = 1;
    td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_R11G11B10_FLOAT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> target, scene;
    HR(device->CreateTexture2D(&td, nullptr, &target), "HDR target");
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    HR(device->CreateTexture2D(&td, nullptr, &scene), "scene copy");
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11ShaderResourceView> sceneView;
    HR(device->CreateRenderTargetView(target.Get(), nullptr, &rtv), "RTV");
    HR(device->CreateShaderResourceView(scene.Get(), nullptr, &sceneView),
       "scene SRV");
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    HR(device->CreateTexture2D(&td, nullptr, &staging), "readback");
    auto background = Read(fixtureRoot/"background.rgba");
    if (background.size() != W * H * 4)
      throw std::runtime_error("fixture dimensions");
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.CPUAccessFlags = 0;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    D3D11_SUBRESOURCE_DATA data{background.data(), W * 4, 0};
    ComPtr<ID3D11Texture2D> bg;
    ComPtr<ID3D11ShaderResourceView> bgView;
    HR(device->CreateTexture2D(&td, &data, &bg), "background");
    HR(device->CreateShaderResourceView(bg.Get(), nullptr, &bgView),
       "background SRV");
    auto bgPS =
        Compile("Texture2D image:register(t0);SamplerState "
                "samp:register(s0);float4 PS(float4 p:SV_POSITION,float2 "
                "uv:TEXCOORD0):SV_TARGET{return image.Sample(samp,uv);}",
                "PS", "ps_5_0");
    ComPtr<ID3D11PixelShader> backgroundPS;
    HR(device->CreatePixelShader(bgPS->GetBufferPointer(),
                                 bgPS->GetBufferSize(), nullptr, &backgroundPS),
       "background PS");
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;
    HR(device->CreateSamplerState(&sd, &sampler), "sampler");
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    ComPtr<ID3D11RasterizerState> raster;
    HR(device->CreateRasterizerState(&rd, &raster), "rasterizer");
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = FALSE;
    dd.StencilEnable = FALSE;
    ComPtr<ID3D11DepthStencilState> depth;
    HR(device->CreateDepthStencilState(&dd, &depth), "depth");
    D3D11_BLEND_DESC bd{};
    auto &b = bd.RenderTarget[0];
    b.BlendEnable = TRUE;
    b.SrcBlend = D3D11_BLEND_ONE;
    b.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    b.BlendOp = D3D11_BLEND_OP_ADD;
    b.SrcBlendAlpha = D3D11_BLEND_ONE;
    b.DestBlendAlpha = D3D11_BLEND_ZERO;
    b.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    b.RenderTargetWriteMask = 7;
    ComPtr<ID3D11BlendState> normal, filter;
    HR(device->CreateBlendState(&bd, &normal), "normal blend");
    b.SrcBlend = D3D11_BLEND_ZERO;
    b.DestBlend = D3D11_BLEND_SRC_COLOR;
    b.SrcBlendAlpha = D3D11_BLEND_ZERO;
    b.DestBlendAlpha = D3D11_BLEND_ONE;
    HR(device->CreateBlendState(&bd, &filter), "filter blend");
    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(Quad);
    cbd.Usage = D3D11_USAGE_DEFAULT;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> cb;
    HR(device->CreateBuffer(&cbd, nullptr, &cb), "constant buffer");
    // PS b1: the engine-lighting candidate. A null upload binds an explicit
    // zero block so the shader's env branch stays off and the accepted output
    // is unchanged.
    D3D11_BUFFER_DESC ebd{};
    ebd.ByteWidth = sizeof(ovl::ShaderEnvironmentConstants);
    ebd.Usage = D3D11_USAGE_DEFAULT;
    ebd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> envCB;
    HR(device->CreateBuffer(&ebd, nullptr, &envCB), "environment constant buffer");
    const std::filesystem::path definitionPath =
        fixtureRoot/"NativeOverlays/ncr-visor/motion-lab.json";
    ovl::OverlayDefinition definition;
    std::string error;
    if (!ovl::ParseOverlay(Read(definitionPath), definition, error))
      throw std::runtime_error(error);
    struct Maps {
      ComPtr<ID3D11ShaderResourceView> colour, normal, material;
    };
    std::vector<Maps> maps(definition.layers.size());
    for (unsigned n = 0; n < maps.size(); ++n) {
      auto load = [&](const std::string &file,
                      ComPtr<ID3D11ShaderResourceView> &view) {
        if (!file.empty())
          HR(DirectX::CreateDDSTextureFromFile(
                 device.Get(),
                 (definitionPath.parent_path() / file).wstring().c_str(),
                 nullptr, &view),
             file.c_str());
      };
      load(definition.layers[n].texture, maps[n].colour);
      const auto &l = definition.layers[n];
      const std::string normal = l.glass.dropletsMap.empty() ? l.normalMap : l.glass.dropletsMap;
      const std::string material = l.glass.rivuletsMap.empty() ? l.materialMap : l.glass.rivuletsMap;
      load(normal, maps[n].normal);
      load(material, maps[n].material);
    }
    ComPtr<ID3D11ShaderResourceView> visibilityOriginal,visibilityNeutral;
    if(browVisibilityStudy) {
      HR(DirectX::CreateDDSTextureFromFile(device.Get(),(fixtureRoot/"NativeOverlays/ranger-interior/helmet-material.dds").wstring().c_str(),nullptr,&visibilityOriginal),"original material");
      HR(DirectX::CreateDDSTextureFromFile(device.Get(),(fixtureRoot/"neutral-atlas.dds").wstring().c_str(),nullptr,&visibilityNeutral),"neutral material atlas");
    }
    const auto out = fixtureRoot/"preview";
    std::filesystem::create_directories(out);
    D3D11_VIEWPORT vp{0, 0, float(W), float(H), 0, 1};
    context->RSSetViewports(1, &vp);
    context->RSSetState(raster.Get());
    context->OMSetDepthStencilState(depth.Get(), 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    context->VSSetShader(vertex.Get(), nullptr, 0);
    context->PSSetSamplers(0, 1, sampler.GetAddressOf());
    context->VSSetConstantBuffers(0, 1, cb.GetAddressOf());
    context->PSSetConstantBuffers(0, 1, cb.GetAddressOf());
    context->PSSetConstantBuffers(1, 1, envCB.GetAddressOf());
    auto uploadEnv = [&](const ovl::ShaderEnvironmentConstants *env) {
      ovl::ShaderEnvironmentConstants zero{};
      context->UpdateSubresource(envCB.Get(), 0, nullptr, env ? env : &zero, 0, 0);
    };
    auto draw = [&](Quad &q) {
      context->UpdateSubresource(cb.Get(), 0, nullptr, &q, 0, 0);
      context->Draw(4, 0);
    };
    auto save = [&](const std::string &name) {
      ID3D11ShaderResourceView *nulls[4]{};
      context->PSSetShaderResources(0, 4, nulls);
      context->OMSetRenderTargets(0, nullptr, nullptr);
      context->CopyResource(staging.Get(), target.Get());
      D3D11_MAPPED_SUBRESOURCE read{};
      HR(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &read),
         "readback map");
      std::ofstream file(out / (name + ".ppm"), std::ios::binary);
      file << "P6\n" << W << " " << H << "\n255\n";
      for (unsigned y = 0; y < H; ++y) {
        const auto *row = reinterpret_cast<const unsigned *>(
            static_cast<const unsigned char *>(read.pData) + y * read.RowPitch);
        for (unsigned x = 0; x < W; ++x) {
          unsigned p = row[x];
          unsigned char rgb[]{Encode(Decode(p & 2047, 6)),
                              Encode(Decode((p >> 11) & 2047, 6)),
                              Encode(Decode((p >> 22) & 1023, 5))};
          file.write(reinterpret_cast<char *>(rgb), 3);
        }
      }
      context->Unmap(staging.Get(), 0);
      if (!file)
        throw std::runtime_error("preview write");
    };
    const std::array<std::array<float, 3>, 8> colours{
        {{1, 1, 1},
         {.854902f, .105882f, .105882f},
         {.341176f, .607843f, .850980f},
         {.364706f, .764706f, .298039f},
         {.984314f, .968627f, .909804f},
         {.937255f, .407843f, .090196f},
         {.909804f, .823529f, .568627f},
         {.396078f, .325490f, .792157f}}};
    const char *names[]{"clear",  "red",    "blue",   "green",
                        "bright", "orange", "yellow", "purple"};
    ovl::MaterialScene materialScene;
    {
      // Output-sized scene allocation, but only its top-left quadrant was
      // rendered. Bright padding must never enter material reflection mips.
      const float padding[]{1,0,1,1};
      context->ClearRenderTargetView(rtv.Get(),padding);
      context->OMSetRenderTargets(0,nullptr,nullptr);
      const unsigned activeW=W/2,activeH=H/2;
      const D3D11_BOX region{0,0,0,activeW,activeH,1};
      const std::vector<unsigned> black(activeW*activeH,0);
      context->UpdateSubresource(target.Get(),0,&region,black.data(),activeW*4,0);
      auto smallestMip=[&]() {
        D3D11_TEXTURE2D_DESC desc{};materialScene.texture->GetDesc(&desc);
        const unsigned last=desc.MipLevels-1;
        desc.Width=desc.Height=desc.MipLevels=1;desc.BindFlags=desc.MiscFlags=0;
        desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> readback;
        HR(device->CreateTexture2D(&desc,nullptr,&readback),"active-scene mip readback");
        context->CopySubresourceRegion(readback.Get(),0,0,0,0,materialScene.texture.Get(),last,nullptr);
        D3D11_MAPPED_SUBRESOURCE read{};
        HR(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&read),"active-scene mip map");
        const unsigned value=*static_cast<const unsigned*>(read.pData);
        context->Unmap(readback.Get(),0);return value;
      };
      if(!materialScene.Capture(device.Get(),context.Get(),rtv.Get(),64*1024*1024) || smallestMip()==0)
        throw std::runtime_error("full-scene control did not include bright padding");
      if(!materialScene.Capture(device.Get(),context.Get(),rtv.Get(),64*1024*1024,activeW,activeH) ||
          materialScene.width!=activeW || materialScene.height!=activeH || smallestMip()!=0)
        throw std::runtime_error("active-scene crop leaked padding into reflection mips");
      if(materialScene.Capture(device.Get(),context.Get(),rtv.Get(),64*1024*1024,W+1,H) || materialScene.valid)
        throw std::runtime_error("invalid active extent accepted");
      // Returning to native rendering must recreate a full-sized capture.
      if(!materialScene.Capture(device.Get(),context.Get(),rtv.Get(),64*1024*1024) ||
          materialScene.width!=W || materialScene.height!=H || smallestMip()==0)
        throw std::runtime_error("native-scene capture failed after resize");
      materialScene.Reset();
      std::puts("PASS active scene crop / padding-free reflection mips / native resize");
    }
    auto render = [&](const std::array<float, 3> &colour, float water,
                      float time, bool capture = true,
                      ID3D11PixelShader *diagnosticPixel = nullptr,
                      float ambientGain = 1.f, float normalScale = 1.f,
                      const ovl::DirectionalLightInput* worldLight = nullptr,
                      const ovl::LightVector* sweep = nullptr,
                      const ovl::ShaderEnvironmentConstants* environment = nullptr,
                      const ovl::MaterialDiagnosticControl* diagnostic = nullptr,
                      const ovl::MaterialProjection* viewProjection = nullptr,
                      bool followCamera = true, bool materialCoverage = false, int visibilityMode=0) {
      ID3D11ShaderResourceView *nulls[4]{};
      context->PSSetShaderResources(0, 4, nulls);
      context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
      context->OMSetBlendState(nullptr, nullptr, ~0u);
      context->PSSetShader(backgroundPS.Get(), nullptr, 0);
      context->PSSetShaderResources(0, 1, bgView.GetAddressOf());
      Quad q{};
      q.rect[0] = q.rect[1] = -1;
      q.rect[2] = q.rect[3] = 2;
      q.uvScale[0] = q.uvScale[1] = 1;
      q.transform[1] = float(W) / H;
      if(viewProjection) {
        float worldRect[4]{-1,-1,2,2};
        const float zoom=ovl::ApplyCameraFovProjection(*viewProjection,definition.referenceHorizontalFov,float(W)/H,worldRect);
        q.uvScale[0]=q.uvScale[1]=1.f/zoom;
        q.uvOffset[0]=q.uvOffset[1]=(1.f-1.f/zoom)*.5f;
      }
      if(materialCoverage) {const float clear[4]{};context->ClearRenderTargetView(rtv.Get(),clear);}
      else draw(q);
      materialScene.Invalidate();
      if(!materialCoverage && worldLightingStudy && environment && environment->control[0]>.5f) {
        if(!materialScene.Capture(device.Get(),context.Get(),rtv.Get(),64*1024*1024))throw std::runtime_error(materialScene.status);
        context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
      }
      uploadEnv(environment);
      context->PSSetShader(materialCoverage ? maskPixel.Get() : (diagnosticPixel ? diagnosticPixel : pixel.Get()), nullptr, 0);
      for (unsigned n = 0; n < maps.size(); ++n) {
        if(materialCoverage && !maps[n].normal)continue;
        const auto &l = definition.layers[n];
        const auto &m = l.motionGroup.empty()
                            ? definition.motion
                            : definition.motionGroups.at(l.motionGroup);
        q = {};
        ovl::ComputeLayerRect(l.anchor, W, H, 2560, 1440, q.rect);
        const float depth=l.oversized?std::clamp(l.depth,0.f,4.f):0.f;
        const float rollLimit=(m.rollGain>0?m.maxRoll:0.f)+m.locomotionGain;
        const float over = l.oversized ?
            (m.maxOffset + m.MovementBound() +
             std::sin(rollLimit) * std::max(float(W)/H,float(H)/W)) * depth : 0.f;
        ovl::ApplyLayerOverscan(l.anchor, over, q.rect);
        if(viewProjection && followCamera)
          ovl::ApplyCameraFovProjection(*viewProjection,definition.referenceHorizontalFov,float(W)/H,q.rect);
        q.uvScale[0] = q.uvScale[1] = 1;
        q.transform[1] = float(W) / H;
        q.params[0] = 1;
        q.params[2] = l.scriptTint ? 1.f : 0.f;
        q.tint[0] = q.tint[1] = q.tint[2] = q.tint[3] = 1;
        q.tint[3] = l.opacity;
        if(l.lighting)q.tint[0]=q.tint[1]=q.tint[2]=ambientGain;
        q.surface[0] = maps[n].normal ? 1.f : 0.f;
        q.surface[1] = l.normalStrength * normalScale;
        q.surface[2] = l.roughness;
        q.surface[3] = maps[n].material ? 1.f : 0.f;
        if(useSpecularChannel && maps[n].material) {
          D3D11_SHADER_RESOURCE_VIEW_DESC description{};maps[n].material->GetDesc(&description);
          q.params[3]=float(ovl::MaterialChannelLayout(unsigned(description.Format)));
        }
        if(l.directionalVisibility.enabled && visibilityMode!=3) {
          ovl::ConfigureDirectionalVisibility(q,l.directionalVisibility);
        }
        q.breathing[2] = l.breath ? 1.f : 0.f;
        q.breathing[1] = l.breathMaxOpacity;
        for (int k = 0; k < 3; ++k) {
          q.scriptParams[k] = colour[k];
          q.interiorAmbient[k] = definition.interiorLighting.ambient[k];
          q.keyDirection[k] =
              definition.interiorLighting.lights[0].direction[k];
          q.fillDirection[k] =
              definition.interiorLighting.lights[1].direction[k];
          q.keyColor[k] = definition.interiorLighting.lights[0].color[k];
          q.fillColor[k] = definition.interiorLighting.lights[1].color[k];
        }
        q.glass[0] = l.glass.enabled ? 1.f : 0.f;
        q.glass[1] = l.glass.tintStrength;
        q.glass[2] = water;
        q.glass[3] = l.glass.refractionPixels;
        q.scene[0] = 1.f / W;
        q.scene[1] = 1.f / H;
        q.scene[2] = l.glass.enabled && water > 0 && capture ? 1.f : 0.f;
        q.scene[3] = 2560.f / 1440;
        q.wet[0] = time;
        q.timing[0] = time;
        if(diagnostic) {
          auto perLayer=environment ? *environment : ovl::ShaderEnvironmentConstants{};
          const float manual[3]{1,1,1};
          ovl::ApplyMaterialDiagnosticConstants(*diagnostic,"fixture",manual,q,perLayer);
          uploadEnv(&perLayer);
        }
        q.wet[1] = water;
        q.wet[2] = ambientGain;
        q.wet[3] = 0.f;
        if(!l.glass.enabled) {
          const float manual[3]{1,1,1};ovl::ConfigureMaterialLighting(q,manual,false);
          if(viewProjection)ovl::ConfigureMaterialView(q,*viewProjection);
          if(worldLightingStudy && materialScene.valid) {
            const ovl::MaterialProjection projection=viewProjection?*viewProjection:ovl::MaterialProjection{{.9f,1.6f},{0,0},true};
            ovl::ConfigureMaterialScene(q,projection,W,H,materialScene.linear);
          }
          ID3D11ShaderResourceView* clean=q.scene[2]>.5f ? materialScene.view.Get() : nullptr;
          context->PSSetShaderResources(3,1,&clean);
        }
        if(l.lighting) {
          if(worldLight)ovl::ApplyDirectionalLight(q,*worldLight);
          if(sweep)ovl::ApplyDiagnosticSweep(q,*sweep);
        }
        if (l.glass.enabled && water > 0 && capture) {
          context->PSSetShaderResources(0, 4, nulls);
          context->OMSetRenderTargets(0, nullptr, nullptr);
          context->CopyResource(scene.Get(), target.Get());
          context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
          context->PSSetShaderResources(3, 1, sceneView.GetAddressOf());
        }
        context->PSSetShaderResources(0, 1, maps[n].colour.GetAddressOf());
        context->PSSetShaderResources(1, 1, maps[n].normal.GetAddressOf());
        ID3D11ShaderResourceView* materialView=maps[n].material.Get();
        if(browVisibilityStudy && l.directionalVisibility.enabled) {
          if(visibilityMode==2)materialView=visibilityNeutral.Get();
          if(visibilityMode==3)materialView=visibilityOriginal.Get();
        }
        context->PSSetShaderResources(2,1,&materialView);
        context->OMSetBlendState(l.glass.enabled && (water == 0 || !capture)
                                     ? filter.Get()
                                     : normal.Get(),
                                 nullptr, ~0u);
        draw(q);
      }
    };
#include "DirectionalVisibilityStudy.inl"
    if(directionalStudy) {
      render(colours[0],0,0,true,nullptr,.45f);save("baseline");
      for(int n=0;n<8;++n) {
        const float angle=float(n)*6.28318530718f/8;
        ovl::LightVector direction{std::cos(angle)*.93f,std::sin(angle)*.93f,.37f};
        float normalized[3]{};ovl::Normalize3(direction.data(),normalized);
        std::copy(normalized,normalized+3,direction.begin());
        render(colours[0],0,0,true,nullptr,.45f,1.f,nullptr,&direction);save("sweep-"+std::to_string(n));
        render(colours[0],0,0,true,nullptr,.45f,0.f,nullptr,&direction);save("sweep-flat-"+std::to_string(n));
      }
      ovl::SunLightSample sun{};
      sun.valid=sun.directionValid=sun.colorValid=true;sun.timestamp=10;sun.dimmer=1;
      const float capturedRay[3]{-.654f,.569f,-.499f};std::copy(capturedRay,capturedRay+3,sun.worldRay);
      for(int c=0;c<3;++c)sun.diffuse[c]=.75f;
      const auto camera=[](float yaw,float pitch,float roll) {
        ovl::LightCameraSample v{};v.timestamp=10;v.valid=v.outdoors=true;
        const float sy=std::sin(yaw),cy=std::cos(yaw),sp=std::sin(pitch),cp=std::cos(pitch),sr=std::sin(roll),cr=std::cos(roll);
        const float f[3]{sy*cp,cy*cp,sp},u[3]{-sy*sp,-cy*sp,cp},r[3]{cy,-sy,0};
        for(int c=0;c<3;++c){v.rows[0][c]=f[c];v.rows[1][c]=u[c]*cr-r[c]*sr;v.rows[2][c]=r[c]*cr+u[c]*sr;}
        return v;
      };
      const auto frame=[&](const std::string& name,float yaw,float pitch,float roll,float ambient) {
        const auto input=ovl::BuildDirectionalLight(sun,camera(yaw,pitch,roll),10.05);
        if(!input.valid)throw std::runtime_error("invalid directional fixture");
        std::cout << "world-frame " << name << " view=" << input.towardLight[0] << "," << input.towardLight[1] << "," << input.towardLight[2] << "\n";
        render(colours[0],0,0,true,nullptr,ambient,1.f,&input);save(name);
      };
      for(int n=0;n<4;++n)frame("world-yaw-"+std::to_string(n*90),n*1.57079632679f,0,0,.45f);
      frame("world-pitch-up",0,.78539816339f,0,.45f);frame("world-pitch-down",0,-.78539816339f,0,.45f);
      frame("world-roll-left",0,0,-.52359877559f,.45f);frame("world-roll-right",0,0,.52359877559f,.45f);
      sun.diffuse[0]=.237f;sun.diffuse[1]=.315f;sun.diffuse[2]=.404f;
      render(colours[0],0,0,true,nullptr,.15f);save("baseline-night");
      frame("world-night",0,0,0,.15f);
      ovl::DirectionalLightInput invalid{};
      render(colours[0],0,0,true,nullptr,.45f,1.f,&invalid);save("world-fallback");
      std::cout << "PASS: actual unchanged HLSL/DDS 8-direction obvious sweep with flat controls, world-fixed captured ray under yaw/pitch/roll, raw night colour and invalid fallback; synthetic camera, not gameplay calibration\n";
      return 0;
    }
    if(engineStudy) {
      // Synthetic engine inputs with a plausible directional-ambient form.
      auto ambientRows = [](float yaw, float scale, float base) {
        ovl::ShaderEnvironmentConstants e{};
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        e.ambient[0][0] = cy * scale; e.ambient[0][2] = -sy * scale; e.ambient[0][3] = base;
        e.ambient[1][1] = scale; e.ambient[1][3] = base;
        e.ambient[2][0] = sy * scale; e.ambient[2][2] = cy * scale; e.ambient[2][3] = base;
        return e;
      };
      auto sun = [](float x, float y, float z, float i) {
        ovl::ShaderEnvironmentConstants e{};
        const float length = std::sqrt(x * x + y * y + z * z);
        e.sunDirection[0] = x / length; e.sunDirection[1] = y / length; e.sunDirection[2] = z / length;
        e.sunColor[0] = i; e.sunColor[1] = i * .92f; e.sunColor[2] = i * .82f;
        e.control[2] = 1;
        return e;
      };
      auto lamp = [](float x, float y, float z, float i) {
        ovl::ShaderEnvironmentConstants e{};
        e.lightPosition[0][0] = x; e.lightPosition[0][1] = y; e.lightPosition[0][2] = z;
        e.lightPosition[0][3] = 420.f;
        e.lightColor[0][0] = i; e.lightColor[0][1] = i * .78f; e.lightColor[0][2] = i * .55f;
        e.lightColor[0][3] = 1.f;
        e.lightFalloff[0][0] = .05f; e.lightFalloff[0][1] = .95f; e.lightFalloff[0][2] = 2.f;
        e.control[1] = 1;
        return e;
      };
      auto combine = [&](std::initializer_list<ovl::ShaderEnvironmentConstants> parts) {
        ovl::ShaderEnvironmentConstants e{};
        for(const auto &part : parts) {
          for(int c = 0; c < 3; ++c) {
            for(int j = 0; j < 4; ++j) {
              e.ambient[c][j] += part.ambient[c][j];
              e.lightColor[c][j] += part.lightColor[c][j];
              e.lightFalloff[c][j] += part.lightFalloff[c][j];
              e.lightPosition[c][j] += part.lightPosition[c][j];
            }
            e.sunDirection[c] += part.sunDirection[c];
            e.sunColor[c] += part.sunColor[c];
            e.viewToWorld[0][c] += part.viewToWorld[0][c];
            e.viewToWorld[1][c] += part.viewToWorld[1][c];
            e.viewToWorld[2][c] += part.viewToWorld[2][c];
          }
          e.control[1] += part.control[1];
          e.control[2] = std::max(e.control[2], part.control[2]);
        }
        e.control[0] = 1;
        // Diagnostic only: the shader reads the specular weight from params.w.
        e.control[3] = specularStudy ? 1.f : 0.f;
        e.ambientGain[0] = .8f;
        // Identity camera basis: right/up/toward-viewer, so the view-space
        // normal doubles as the world normal for the ambient rows.
        e.viewToWorld[0][0] = 1;
        e.viewToWorld[1][1] = 1;
        e.viewToWorld[2][2] = 1;
        return e;
      };
      auto env = [&](const char *name, ovl::ShaderEnvironmentConstants e) {
        e.control[0] = 1;
        if(e.control[3] > 1.5f) e.control[3] = 0;
        render(colours[0], 0, 0, false, nullptr, .45f, 1.f, nullptr, nullptr, &e);
        save(name);
      };
      render(colours[0], 0, 0, false, nullptr, .45f);
      save("engine-baseline");
      auto sky = ambientRows(.35f, .45f, .06f);
      env("engine-sky", combine({sky}));
      auto shadow = ambientRows(.35f + 3.14159265f, .10f, 0.0f);
      env("engine-shadow", combine({shadow}));
      env("engine-sun", combine({sky, sun(.8f, .25f, .55f, .55f)}));
      env("engine-lamp", combine({shadow, lamp(-220.f, -60.f, 120.f, 1.4f)}));
      env("engine-all", combine({sky, sun(.8f, .25f, .55f, .45f), lamp(-220.f, -60.f, 120.f, 1.0f)}));
      if(specularStudy || materialV2Study) {
        // Isolate material channels with exact float textures; these assertions do not
        // depend on the authored artwork or synthetic world-light reader.
        auto solid = [&](const std::array<float,4>& value) {
          D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=d.MipLevels=d.ArraySize=1;
          d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;d.SampleDesc.Count=1;
          d.Usage=D3D11_USAGE_IMMUTABLE;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
          D3D11_SUBRESOURCE_DATA initial{value.data(),16,0};
          ComPtr<ID3D11Texture2D> t;ComPtr<ID3D11ShaderResourceView> srv;
          HR(device->CreateTexture2D(&d,&initial,&t),"specular solid texture");
          HR(device->CreateShaderResourceView(t.Get(),nullptr,&srv),"specular solid SRV");
          return srv;
        };
        auto colour=solid({.25f,.25f,.25f,1.f}), black=solid({0.f,0.f,0.f,1.f}), flat=solid({.5f,.5f,1.f,1.f});
        auto isolated = [&](float roughness,float strength,bool enabled,bool diffuseOnly=false,float opacity=1.f,bool engineOnly=false,const ovl::ShaderEnvironmentConstants* overrideEnv=nullptr,bool blackSurface=true,float metallic=0.f,float ao=1.f,float normalX=0.f,bool packed=false,const ovl::MaterialDiagnosticControl* diagnostic=nullptr,ID3D11PixelShader* overridePixel=nullptr,float tintGain=1.f) {
          auto material=solid({roughness,strength,metallic,ao});
          auto normal=normalX==0 ? flat : solid({normalX*.5f+.5f,.5f,1.f,1.f});
          ID3D11ShaderResourceView* views[]{engineOnly && blackSurface ? black.Get() : colour.Get(),normal.Get(),material.Get(),nullptr};
          context->PSSetShaderResources(0,4,views);
          context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
          context->OMSetBlendState(nullptr,nullptr,~0u);
          context->PSSetShader(overridePixel ? overridePixel : pixel.Get(),nullptr,0);
          ovl::ShaderEnvironmentConstants env{};
          if(engineOnly) {
            env.control[0]=env.control[2]=1;env.sunDirection[0]=1;env.sunDirection[2]=.1f;
            env.sunColor[0]=env.sunColor[1]=env.sunColor[2]=.5f;
          }
          if(overrideEnv)env=*overrideEnv;
          Quad q{};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;
          q.uvScale[0]=q.uvScale[1]=1;q.transform[1]=float(W)/H;
          q.tint[0]=q.tint[1]=q.tint[2]=tintGain;q.tint[3]=opacity;
          q.params[0]=1;q.params[3]=enabled ? (packed ? 3.f : 1.f) : 0.f;
          q.surface[0]=q.surface[1]=q.surface[3]=1;q.surface[2]=.5f;
          q.keyDirection[2]=q.fillDirection[2]=1;
          for(int ch=0;ch<3;++ch) {q.interiorAmbient[ch]=engineOnly ? 0.f : .5f;q.keyColor[ch]=(diffuseOnly || engineOnly) ? 0.f : .5f;}
          const float materialManual[3]{1,1,1};ovl::ConfigureMaterialLighting(q,materialManual,false);
          if(diagnostic) {
            const float manual[3]{1,1,1};
            ovl::ApplyMaterialDiagnosticConstants(*diagnostic,"fixture",manual,q,env);
          }
          uploadEnv(&env);
          draw(q);
          ID3D11ShaderResourceView* nulls[4]{};context->PSSetShaderResources(0,4,nulls);
          context->OMSetRenderTargets(0,nullptr,nullptr);context->CopyResource(staging.Get(),target.Get());
          D3D11_MAPPED_SUBRESOURCE read{};HR(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&read),"isolated specular readback");
          const unsigned p=*static_cast<const unsigned*>(read.pData);context->Unmap(staging.Get(),0);
          return Decode(p & 2047,6);
        };
        const float zero=isolated(.5f,0.f,true), half=isolated(.5f,.5f,true), full=isolated(.5f,1.f,true);
        if(!(full>half && half>zero && std::abs(half-(zero+full)*.5f)<.004f))
          throw std::runtime_error("G does not independently scale authored highlights");
        if(isolated(.5f,0.f,false)!=isolated(.5f,1.f,false) || isolated(.5f,1.f,false)!=full)
          throw std::runtime_error("disabled G flag changes legacy highlight pixels");
        if(isolated(.5f,0.f,true,true)>isolated(.5f,1.f,true,true))
          throw std::runtime_error("G incorrectly reduces ambient reflection");
        if(isolated(.2f,0.f,true)!=isolated(.9f,0.f,true) || !(isolated(.2f,1.f,true)>isolated(.9f,1.f,true)))
          throw std::runtime_error("roughness and independent specular controls are coupled incorrectly");
        if(isolated(.05f,1.f,true)<isolated(.2f,1.f,true))
          throw std::runtime_error("smooth GGX peak inverted by the numerical denominator floor");
        if(std::abs(isolated(.5f,1.f,true,false,.5f)-full*.5f)>.004f)
          throw std::runtime_error("specular channel breaks premultiplied opacity");
        const float grazingZero=isolated(.5f,0.f,true,false,1.f,true);
        const float grazingFull=isolated(.5f,1.f,true,false,1.f,true);
        if(grazingZero!=0.f || (materialOnly ? grazingFull!=0.f : grazingFull<=0.f))
          throw std::runtime_error("invalid grazing response or material-only environment exclusion");
        if(!materialOnly) {
          ovl::ShaderEnvironmentConstants sunTest{};sunTest.control[0]=sunTest.control[2]=1;
          sunTest.sunDirection[2]=1;sunTest.sunColor[2]=1;
          if(isolated(.5f,1.f,true,false,1.f,true,&sunTest)!=0.f)
            throw std::runtime_error("blue-only sun creates a red specular highlight");
          sunTest.sunColor[0]=1;
          const float sunFull=isolated(.5f,1.f,true,false,1.f,true,&sunTest);
          sunTest.sunColor[0]=.5f;
          if(sunFull<=0.f || std::abs(isolated(.5f,1.f,true,false,1.f,true,&sunTest)-sunFull*.5f)>.001f)
            throw std::runtime_error("sun specular does not scale with source radiance");
          ovl::ShaderEnvironmentConstants local{};local.control[0]=local.control[1]=1;
          local.lightPosition[0][2]=10;local.lightPosition[0][3]=100;
          local.lightColor[0][0]=local.lightColor[0][3]=1;
          local.lightFalloff[0][1]=1;local.lightFalloff[0][2]=2;
          const float nearPixel=isolated(.5f,1.f,true,false,1.f,true,&local);
          local.lightPosition[0][2]=90;
          const float farPixel=isolated(.5f,1.f,true,false,1.f,true,&local);
          const float ratio=ovl::EnvironmentFalloff(90,100)/ovl::EnvironmentFalloff(10,100);
          if(nearPixel<=0.f || farPixel>=nearPixel || std::abs(farPixel-nearPixel*ratio)>.0001f)
            throw std::runtime_error("local specular ignores native distance attenuation");
          ovl::ShaderEnvironmentConstants ambientTest{};ambientTest.control[0]=1;ambientTest.ambientGain[0]=1;
          ambientTest.viewToWorld[0][1]=ambientTest.viewToWorld[1][2]=ambientTest.viewToWorld[2][0]=1;
          ambientTest.ambient[0][0]=.5f;ambientTest.ambient[0][3]=.1f;
          const float ambientPixel=isolated(.5f,0.f,true,false,1.f,true,&ambientTest,false);
          const float decodedAlbedo=std::pow((.25f+.055f)/1.055f,2.4f);
          if(std::abs(ambientPixel-decodedAlbedo*std::pow(.6f,2.2f))>.0003f)
            throw std::runtime_error("view-to-world normal is transposed for a non-symmetric camera basis");
          std::cout << "PASS: actual HLSL non-symmetric ambient basis, tinted/zero-channel sun, sun intensity, local specular attenuation\n";
        }
        std::cout << "PASS: isolated HLSL G0/Ghalf/G1, channel fallback, roughness independence, premultiplied opacity, grazing engine G0\n";
        if(materialV2Study) {
          const auto sample=[&](float metallic,float ao,float nx=0.f,float gain=1.f) {
            return isolated(.4f,gain,true,true,1.f,false,nullptr,false,metallic,ao,nx,true);
          };
          const float open=sample(0,1,0,0),contact=sample(0,.25f,0,0);
          if(open<=0 || std::abs(contact-open*.25f)>.0004f)
            throw std::runtime_error("AO does not scale indirect diffuse independently");
          if(isolated(.4f,0,true,true,1,false,nullptr,false,0,.1f,0,false)!=open)
            throw std::runtime_error("RG/BC5 fallback incorrectly reads missing AO");
          const float metalFace=sample(1,1),metalBevel=sample(1,1,.92f);
          if(metalFace<=0 || metalBevel<metalFace*1.8f)
            throw std::runtime_error("ambient-fed metal lacks bevel/reflection shaping");
          ovl::ShaderEnvironmentConstants sunOnly{};sunOnly.control[0]=sunOnly.control[2]=1;
          sunOnly.sunDirection[2]=1;sunOnly.sunColor[0]=sunOnly.sunColor[1]=sunOnly.sunColor[2]=.6f;
          const float directOpen=isolated(.4f,.5f,true,false,1,true,&sunOnly,false,.7f,1,0,true);
          const float directAO=isolated(.4f,.5f,true,false,1,true,&sunOnly,false,.7f,.05f,0,true);
          if(directOpen!=directAO)throw std::runtime_error("AO incorrectly darkens unshadowed direct light");
          ovl::ShaderEnvironmentConstants dark{};
          if(isolated(.4f,1,true,false,1,true,&dark,false,1,1,.92f,true)!=0)
            throw std::runtime_error("material/environment approximation glows without illumination");
          if(sample(1,.05f)>=sample(1,1))throw std::runtime_error("occluded metal reflection is not suppressed");
          const float faded=isolated(.4f,1,true,true,.5f,false,nullptr,false,1,1,.92f,true);
          if(std::abs(faded-metalBevel*.5f)>.0004f)throw std::runtime_error("material AO replaced coverage/opacity");
          std::cout << "PASS: material v2 actual HLSL AO indirect-only, BC5 neutral AO, metal bevel under ambient, zero-light black, reflection occlusion and independent opacity\n";
        }
        auto baselineCode=Compile(Read(fixtureRoot.parent_path()/"baseline-layer.hlsl"),"PSMain","ps_5_0");
        ComPtr<ID3D11PixelShader> baselinePixel;
        HR(device->CreatePixelShader(baselineCode->GetBufferPointer(),baselineCode->GetBufferSize(),nullptr,&baselinePixel),"archived installed PS");
        if(worldLightingStudy) {
          ovl::ShaderEnvironmentConstants room{};room.control[0]=1;room.control[1]=2;room.ambientGain[0]=.8f;
          for(unsigned c=0;c<3;++c){room.viewToWorld[c][c]=1;room.ambient[c][3]=.05f-.005f*c;}
          room.lightPosition[0][0]=-35;room.lightPosition[0][1]=45;room.lightPosition[0][2]=60;room.lightPosition[0][3]=220;
          room.lightPosition[1][0]=70;room.lightPosition[1][1]=-20;room.lightPosition[1][2]=40;room.lightPosition[1][3]=200;
          for(unsigned i=0;i<2;++i){room.lightFalloff[i][1]=1;room.lightFalloff[i][2]=2;room.lightColor[i][3]=1;}
          room.lightColor[0][0]=.4f;room.lightColor[0][1]=.27f;room.lightColor[0][2]=.15f;
          room.lightColor[1][0]=.07f;room.lightColor[1][1]=.15f;room.lightColor[1][2]=.25f;
          if(viewProjectionStudy) {
            if(definition.referenceHorizontalFov<=0)throw std::runtime_error("view study requires explicit unzoomed projection reference");
            const float ref=1/std::tan(definition.referenceHorizontalFov*3.14159265358979323846f/360.f);
            const ovl::MaterialProjection hip{{ref,ref*float(W)/H},{0,0},true};
            render(colours[0],0,0,true,baselinePixel.Get(),.10757f,1,nullptr,nullptr,&room,nullptr,&hip,false);save("installed-world-lighting");
            render(colours[0],0,0,true,nullptr,.10757f,1,nullptr,nullptr,&room,nullptr,&hip,false);save("perspective-rest-locked");
            render(colours[0],0,0,true,nullptr,.10757f,1,nullptr,nullptr,&room,nullptr,&hip,true);save("perspective-rest-follow");
            if(Read(out/"perspective-rest-locked.ppm")!=Read(out/"perspective-rest-follow.ppm"))throw std::runtime_error("FOV following changed the resting frame");
            ovl::MaterialDiagnosticControl neutral;neutral.enabled=true;neutral.neutralActorGain=true;std::copy_n("fixture",8,neutral.owner.begin());
            render(colours[0],0,0,true,nullptr,.10757f,1,nullptr,nullptr,&room,&neutral,&hip,true);save("perspective-neutral-actor");
            if(Read(out/"perspective-rest-follow.ppm")!=Read(out/"perspective-neutral-actor.ppm"))throw std::runtime_error("perspective reintroduced actor scalar on captured materials");
            auto aimed=hip;aimed.scale[0]*=1.35f;aimed.scale[1]*=1.35f;
            render(colours[0],0,0,true,nullptr,.10757f,1,nullptr,nullptr,&room,nullptr,&aimed,false);save("aimed-screen-locked");
            render(colours[0],0,0,true,nullptr,.10757f,1,nullptr,nullptr,&room,nullptr,&aimed,true);save("aimed-projection-follow");
            if(Read(out/"aimed-screen-locked.ppm")==Read(out/"aimed-projection-follow.ppm"))throw std::runtime_error("aimed frame did not respond to projection");
            render(colours[0],0,0,true,nullptr,.10757f,1,nullptr,nullptr,&room,nullptr,&hip,true,true);save("coverage-rest");
            render(colours[0],0,0,true,nullptr,.10757f,1,nullptr,nullptr,&room,nullptr,&aimed,true,true);save("coverage-aimed");
            render(colours[0],0,0,true,nullptr,.10757f,1,nullptr,nullptr,&room,nullptr,&hip,true);save("projection-release");
            if(Read(out/"projection-release.ppm")!=Read(out/"perspective-rest-follow.ppm"))throw std::runtime_error("projection release accumulated drift");
            std::cout << "PASS: view projection real DDS at 2560x1440; exact rest/follow and release identity, scoped actor isolation, aimed crop; synthetic room NOT game exposure/visibility/performance calibration\n";
            return 0;
          }
          render(colours[0],0,0,true,baselinePixel.Get(),.10757f,1,nullptr,nullptr,&room);save("previous-diagnostic-renderer");
          render(colours[0],0,0,true,nullptr,.10757f,1,nullptr,nullptr,&room);save("world-lighting");
          ovl::MaterialDiagnosticControl neutral;neutral.enabled=true;neutral.neutralActorGain=true;
          std::copy_n("fixture",8,neutral.owner.begin());
          render(colours[0],0,0,true,nullptr,.10757f,1,nullptr,nullptr,&room,&neutral);save("world-neutral-actor-gain");
          ovl::ShaderEnvironmentConstants dark{};dark.control[0]=1;
          render(colours[0],0,0,true,nullptr,.10757f,1,nullptr,nullptr,&dark);save("scene-only-reflection");
          std::cout << "PASS: world lighting real DDS at 2560x1440, fixed overscan/artwork, production scene-copy helper; synthetic room is NOT game exposure/visibility calibration\n";
          return 0;
        }
        if(diagnosticStudy) {
          ovl::ShaderEnvironmentConstants mixed{};mixed.control[0]=mixed.control[2]=1;mixed.control[1]=2;
          mixed.ambientGain[0]=.8f;mixed.viewToWorld[0][0]=mixed.viewToWorld[1][1]=mixed.viewToWorld[2][2]=1;
          for(unsigned ch=0;ch<3;++ch){mixed.ambient[ch][3]=.3f;mixed.sunColor[ch]=.6f;}
          mixed.sunDirection[2]=1;
          for(unsigned li=0;li<2;++li) {
            mixed.lightPosition[li][0]=float(li)*10;mixed.lightPosition[li][2]=20;mixed.lightPosition[li][3]=100;
            mixed.lightFalloff[li][1]=1;mixed.lightFalloff[li][2]=2;
            for(unsigned ch=0;ch<3;++ch)mixed.lightColor[li][ch]=.2f+float(li)*.1f;
            mixed.lightColor[li][3]=1;
          }
          const auto control=[](unsigned mode,unsigned source=0) {
            ovl::MaterialDiagnosticControl c;c.enabled=true;c.mode=mode;c.source=source;
            std::copy_n("fixture",8,c.owner.begin());return c;
          };
          const auto probe=[&](const ovl::MaterialDiagnosticControl* c=nullptr,float nx=.6f,float opacity=1.f,float gain=1.f,ID3D11PixelShader* shader=nullptr,const ovl::ShaderEnvironmentConstants* environment=nullptr) {
            return isolated(.4f,.7f,true,false,opacity,false,environment ? environment : &mixed,false,.65f,.3f,nx,true,c,shader,gain);
          };
          const auto close=[](float a,float b,float tolerance=.003f){return std::abs(a-b)<=tolerance;};
          const auto srgb=[](float a){return a<=.04045f ? a/12.92f : std::pow((a+.055f)/1.055f,2.4f);};
          for(unsigned mode=1;mode<=5;++mode) {
            auto c=control(mode);const float expected=mode==1?.8f:mode==2?.4f:mode==3?.7f:mode==4?.65f:.3f;
            const float actual=probe(&c);
            // R11_FLOAT has six mantissa bits; .60 has a .0078125 ULP.
            if(!close(actual,srgb(expected),.004f))throw std::runtime_error("raw diagnostic channel "+std::to_string(mode)+" actual="+std::to_string(actual)+" expected="+std::to_string(srgb(expected)));
            if(!close(probe(&c,.6f,.5f),probe(&c)*.5f,.002f))throw std::runtime_error("raw diagnostic replaces layer opacity");
          }
          auto ambient=control(6),direct=control(7),specular=control(8),diffuse=control(9);
          if(!close(probe(),probe(&ambient)+probe(&direct),.004f) || !close(probe(),probe(&specular)+probe(&diffuse),.004f))
            throw std::runtime_error("lighting diagnostic components do not reconstruct normal shading");
          float sum=0;for(unsigned source : {2u,3u,4u,5u}){auto c=control(7,source);sum+=probe(&c);}
          if(!close(probe(&direct),sum,.004f))throw std::runtime_error("single-light/source filters leak or omit contributions");
          auto a=control(6,1),b=control(6,2);
          if(!close(probe(&ambient),probe(&a),.002f) || probe(&b)<=0)throw std::runtime_error("engine ambient must replace authored fallback while both remain independently inspectable");
          direct.exposureStops=2;auto normalDirect=control(7);
          if(!close(probe(&direct),probe(&normalDirect)*4.f,.01f))throw std::runtime_error("diagnostic stops do not scale linear radiance");
          auto flatControl=control(0);flatControl.flatNormals=true;
          if(!close(probe(&flatControl),probe(nullptr,0),.0001f))throw std::runtime_error("flat-normal override does not isolate normal response");
          auto neutralGain=control(6,1);neutralGain.neutralActorGain=true;
          if(!close(probe(&neutralGain,.6f,1,.037f),probe(&a),.0001f))throw std::runtime_error("neutral actor gain modifies or retains the wrong multiplier");
          auto raw=control(2);raw.exposureStops=8;
          if(!close(probe(&raw),srgb(.4f),.002f))throw std::runtime_error("lighting exposure contaminates raw material diagnostic");
          ovl::ShaderEnvironmentConstants dark{};
          for(unsigned mode=6;mode<=9;++mode) {
            auto c=control(mode,1);c.exposureStops=8;
            if(probe(&c,.6f,1,1,nullptr,&dark)!=0)throw std::runtime_error("lighting diagnostic invents radiance in darkness");
          }
          auto off=control(0);off.enabled=false;
          for(float roughness : {.05f,.5f,.95f})for(float metallic : {0.f,1.f})for(float nx : {0.f,.8f}) {
            const float before=isolated(roughness,.7f,true,false,1,false,&mixed,false,metallic,.4f,nx,true,&off);
            const float after=isolated(roughness,.7f,true,false,1,false,&mixed,false,metallic,.4f,nx,true);
            if(before!=after)throw std::runtime_error("disabled diagnostics differ from current default material lighting");
          }
          auto normal=control(0);
          if(probe(&normal)!=probe())throw std::runtime_error("normal audit mode changes production shading");
          useSpecularChannel=true;
          render(colours[0],0,0,false,nullptr,.037f,1.f,nullptr,nullptr,&mixed,&off);
          save("diagnostic-default-before");
          render(colours[0],0,0,false,nullptr,.037f,1.f,nullptr,nullptr,&mixed);
          save("diagnostic-default-after");
          if(Read(out/"diagnostic-default-before.ppm")!=Read(out/"diagnostic-default-after.ppm"))
            throw std::runtime_error("disabled diagnostic full-frame render differs from current default shader");
          for(unsigned mode=0;mode<ovl::kMaterialDiagnosticModes.size();++mode) {
            auto c=control(mode);
            render(colours[0],0,0,false,nullptr,.037f,1.f,nullptr,nullptr,&mixed,&c);
            save("diagnostic-"+std::string(ovl::kMaterialDiagnosticModes[mode]));
          }
          std::cout<<"PASS: material diagnostics actual HLSL raw channels/alpha, component sums, source filters, linear exposure, flat normals, actor gain, darkness and exact disabled/current-default probes/full frame\n";
        }
        useSpecularChannel=materialV2Study;
        render(colours[0],0,0,false,baselinePixel.Get(),.45f);
        save("spec-installed-shader");
        auto rig = combine({ambientRows(.35f, .45f, .06f), sun(.8f, .25f, .55f, .55f),
                            lamp(-220.f, -60.f, 120.f, 1.4f)});
        // Authored rig only: isolates the map channel from engine lighting.
        useSpecularChannel = false;
        render(colours[0], 0, 0, false, nullptr, .45f);
        save("spec-authored-legacy");
        useSpecularChannel = true;
        render(colours[0], 0, 0, false, nullptr, .45f);
        save("spec-authored-masked");
        // Engine lighting on, with and without the authored channel.
        useSpecularChannel = false;
        render(colours[0], 0, 0, false, nullptr, .45f, 1.f, nullptr, nullptr, &rig);
        save("spec-env-legacy");
        useSpecularChannel = true;
        render(colours[0], 0, 0, false, nullptr, .45f, 1.f, nullptr, nullptr, &rig);
        save("spec-env-masked");
        render(colours[0], 0, 0, false, nullptr, .45f, 1.f, nullptr, nullptr, &rig);
        save("spec-env-masked-repeat");
        useSpecularChannel = false;
        render(colours[0], 0, 0, false, nullptr, .45f);
        save("spec-baseline");
      }
      // Glass returns before the material branch: identical tint to baseline.
      auto glassEnv = combine({sky, sun(.8f, .25f, .55f, .8f), lamp(-220.f, -60.f, 120.f, 1.6f)});
      render(colours[0], 0, 0, false, nullptr, .45f, 1.f, nullptr, nullptr, &glassEnv);
      save("engine-glass");
      if(materialV2Study) {
        useSpecularChannel=true;
        render(colours[0],0,0,false,nullptr,.45f);save("material-v2-ambient");
        render(colours[0],0,0,false,nullptr,.45f,0.f);save("material-v2-flat-normals");
        render(colours[0],0,0,false,nullptr,.03f);save("material-v2-dark");
        std::cout << "PASS: material v2 real DDS/HDR rendering with runtime overscan; synthetic lighting, not an in-game capture\n";
        return 0;
      }
    }
    if(materialStudy) {
      // Controlled scalar inputs, NOT measured daylight/shade/night values.
      for(auto [name,gain] : std::array<std::pair<const char*,float>,3>{{{"ambient-1",1.f},{"ambient-045",.45f},{"ambient-015",.15f}}}) {
        render(colours[0],0,0,true,nullptr,gain);save(name);
      }
      render(colours[0],0,0,true,nullptr,1.f,0.f);save("flat-normal-control");
      std::cout << "PASS: material study uses actual unchanged layer HLSL, DDS/mips, HDR blending and definition overscan; 3 controlled ambient gains plus flat-normal control at 2560x1440; no game/engine tonemapping certification\n";
      return 0;
    }
    for (unsigned n = 0; n < colours.size(); ++n) {
      render(colours[n], 0, 0);
      save(std::string("tint-") + names[n]);
    }
    render(colours[2], 1, 10, false);
    save("rain-fail-soft");
    if (Read(out / "rain-fail-soft.ppm") != Read(out / "tint-blue.ppm"))
      throw std::runtime_error(
          "capture failure must retain identical dry tint");
    std::cout << "PASS: failed scene-copy path retains exact dry lens tint\n";
    render(colours[2], 1, 10);
    save("rain-detail");
    for (int n = 0; n < 48; ++n) {
      render(colours[2], .85f, 10 + n / 12.f);
      save("rain-" + std::to_string(n));
    }
    std::cout << "PASS: R11G11B10_FLOAT offscreen lens rendering; 8 tints + "
                 "Toadstorm droplet/rivulet flow + 48 frames\n";
    // Combined-frame changes can come entirely from droplet erosion. Isolate
    // rivulets in a LOCAL shader variant so that test cannot hide missing flow.
    // No diagnostic branch or ABI change is added to the shipped shader.
    if (source.find("float2 dropNormal =") != std::string::npos) {
      auto isolatedSource = source;
      const auto begin = isolatedSource.find("float2 dropNormal =");
      const auto end = isolatedSource.find(';', begin);
      isolatedSource.replace(begin, end - begin + 1, "float2 dropNormal = float2(0.0, 0.0);");
      const auto isolatedPS = Compile(isolatedSource, "PSMain", "ps_5_0");
      ComPtr<ID3D11PixelShader> rivuletPixel;
      HR(device->CreatePixelShader(isolatedPS->GetBufferPointer(), isolatedPS->GetBufferSize(),
                                  nullptr, &rivuletPixel), "rivulet-only PS");
      std::string first;
      for (int n = 0; n < 12; ++n) {
        render(colours[2], .85f, 10 + n / 12.f, true, rivuletPixel.Get());
        const auto name = "rivulets-only-" + std::to_string(n);
        save(name);
        const auto frame = Read(out / (name + ".ppm"));
        if (n == 0) first = frame;
        else {
          std::size_t changed = 0;
          for (std::size_t k = 0; k < frame.size(); ++k) changed += frame[k] != first[k];
          if (changed < 3000) throw std::runtime_error("isolated rivulet flow is missing/too faint");
          if (n == 11) std::cout << "PASS: isolated rivulets animate without droplets ("
                                 << changed << " changed RGB bytes over 11/12 s)\n";
        }
      }
    }
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
  }
}

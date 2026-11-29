// Actual D3DCompile + optional offscreen native-shader fixture. No engine/game.
#include "../native/src/DDSTextureLoader11.h"
#include "../native/src/Layout.h"
#include "../native/src/Overlay.h"
#include "../native/src/ShaderConstants.h"
#include "../native/src/DirectionalLighting.h"
#include "../native/src/EngineLighting.h"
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
int main(int argc, char **argv) {
  try {
    std::filesystem::path shaderSource="native/src/shaders/layer.hlsl";
    for(int n=1;n+1<argc;++n)if(std::string(argv[n])=="--shader")shaderSource=argv[n+1];
    const auto source = Read(shaderSource);
    const bool materialOnly=source.find("#define NATIVE_OVERLAYS_MATERIAL_ONLY 1")!=std::string::npos;
    auto vs = Compile(source, "VSMain", "vs_5_0"),
         ps = Compile(source, "PSMain", "ps_5_0");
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
        {"params", 48}, {"glass", 224}, {"scene", 240}, {"wet", 256}};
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
    std::cout << "PASS: actual VS/PS D3DCompile; Quad ABI 272 bytes, scene "
                 "t3, Toadstorm droplets t1 and rivulets t2, ABI 3\n";
    // Accepted Toadstorm maps, not the obsolete pre-Toadstorm glass fixture.
    std::filesystem::path fixtureRoot="build/toadstorm-preview";
    bool compileOnly=false, materialStudy=false, directionalStudy=false, engineStudy=false, specularStudy=false;
    bool useSpecularChannel=false;
    for(int n=1;n<argc;++n) {
      if(std::string(argv[n])=="--compile-only")compileOnly=true;
      else if(std::string(argv[n])=="--root" && n+1<argc)fixtureRoot=argv[++n];
      else if(std::string(argv[n])=="--shader" && n+1<argc)++n;
      else if(std::string(argv[n])=="--material-study")materialStudy=true;
      else if(std::string(argv[n])=="--directional-study")directionalStudy=true;
      else if(std::string(argv[n])=="--engine-study")engineStudy=true;
      else if(std::string(argv[n])=="--specular-study"){engineStudy=true;specularStudy=true;}
      else throw std::runtime_error("expected --compile-only, --material-study, --directional-study or --root PATH");
    }
    if(compileOnly)return 0;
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
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    HR(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(),
                                  nullptr, &vertex),
       "VS");
    HR(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(),
                                 nullptr, &pixel),
       "PS");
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
    auto render = [&](const std::array<float, 3> &colour, float water,
                      float time, bool capture = true,
                      ID3D11PixelShader *diagnosticPixel = nullptr,
                      float ambientGain = 1.f, float normalScale = 1.f,
                      const ovl::DirectionalLightInput* worldLight = nullptr,
                      const ovl::LightVector* sweep = nullptr,
                      const ovl::ShaderEnvironmentConstants* environment = nullptr) {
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
      draw(q);
      uploadEnv(environment);
      context->PSSetShader(diagnosticPixel ? diagnosticPixel : pixel.Get(), nullptr, 0);
      for (unsigned n = 0; n < maps.size(); ++n) {
        const auto &l = definition.layers[n];
        const auto &m = l.motionGroup.empty()
                            ? definition.motion
                            : definition.motionGroups.at(l.motionGroup);
        q = {};
        ovl::ComputeLayerRect(l.anchor, W, H, 2560, 1440, q.rect);
        const float over =
            (m.maxOffset + m.MovementBound() +
             std::sin(m.maxRoll + m.locomotionGain) * (float(W) / H)) *
            l.depth;
        ovl::ApplyLayerOverscan(l.anchor, over, q.rect);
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
        q.params[3] = (useSpecularChannel && maps[n].material) ? 1.f : 0.f;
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
        q.wet[1] = water;
        q.wet[2] = ambientGain;
        q.wet[3] = 0.f;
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
        context->PSSetShaderResources(2, 1, maps[n].material.GetAddressOf());
        context->OMSetBlendState(l.glass.enabled && (water == 0 || !capture)
                                     ? filter.Get()
                                     : normal.Get(),
                                 nullptr, ~0u);
        draw(q);
      }
    };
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
      if(specularStudy) {
        // Isolate R and G with exact float textures; these assertions do not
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
        auto isolated = [&](float roughness,float strength,bool enabled,bool diffuseOnly=false,float opacity=1.f,bool engineOnly=false,const ovl::ShaderEnvironmentConstants* overrideEnv=nullptr,bool blackSurface=true) {
          auto material=solid({roughness,strength,0.f,1.f});
          ID3D11ShaderResourceView* views[]{engineOnly && blackSurface ? black.Get() : colour.Get(),flat.Get(),material.Get(),nullptr};
          context->PSSetShaderResources(0,4,views);
          context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
          context->OMSetBlendState(nullptr,nullptr,~0u);
          context->PSSetShader(pixel.Get(),nullptr,0);
          ovl::ShaderEnvironmentConstants env{};
          if(engineOnly) {
            env.control[0]=env.control[2]=1;env.sunDirection[0]=1;env.sunDirection[2]=.1f;
            env.sunColor[0]=env.sunColor[1]=env.sunColor[2]=.5f;
          }
          uploadEnv(overrideEnv ? overrideEnv : (engineOnly ? &env : nullptr));
          Quad q{};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;
          q.uvScale[0]=q.uvScale[1]=1;q.transform[1]=float(W)/H;
          q.tint[0]=q.tint[1]=q.tint[2]=1;q.tint[3]=opacity;
          q.params[0]=1;q.params[3]=enabled ? 1.f : 0.f;
          q.surface[0]=q.surface[1]=q.surface[3]=1;q.surface[2]=.5f;
          q.keyDirection[2]=q.fillDirection[2]=1;
          for(int ch=0;ch<3;++ch) {q.interiorAmbient[ch]=engineOnly ? 0.f : .5f;q.keyColor[ch]=(diffuseOnly || engineOnly) ? 0.f : .5f;}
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
        if(isolated(.5f,0.f,true,true)!=isolated(.5f,1.f,true,true))
          throw std::runtime_error("G affects diffuse-only pixels");
        if(isolated(.2f,0.f,true)!=isolated(.9f,0.f,true) || !(isolated(.2f,1.f,true)>isolated(.9f,1.f,true)))
          throw std::runtime_error("roughness and independent specular controls are coupled incorrectly");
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
          const float ambientPixel=isolated(.5f,1.f,true,false,1.f,true,&ambientTest,false);
          const float decodedAlbedo=std::pow((.25f+.055f)/1.055f,2.4f);
          if(std::abs(ambientPixel-decodedAlbedo*std::pow(.6f,2.2f))>.0003f)
            throw std::runtime_error("view-to-world normal is transposed for a non-symmetric camera basis");
          std::cout << "PASS: actual HLSL non-symmetric ambient basis, tinted/zero-channel sun, sun intensity, local specular attenuation\n";
        }
        std::cout << "PASS: isolated HLSL G0/Ghalf/G1, legacy flag, diffuse identity, roughness independence, premultiplied opacity, grazing engine G0\n";
        auto baselineCode=Compile(Read(fixtureRoot.parent_path()/"baseline-layer.hlsl"),"PSMain","ps_5_0");
        ComPtr<ID3D11PixelShader> baselinePixel;
        HR(device->CreatePixelShader(baselineCode->GetBufferPointer(),baselineCode->GetBufferSize(),nullptr,&baselinePixel),"archived installed PS");
        useSpecularChannel=false;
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

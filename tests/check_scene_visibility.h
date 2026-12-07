// Real D3D offscreen checks, independent of consumer textures or game assets.
#include "check_scene_study.h"
static int CheckSceneVisibility(ID3DBlob* vsCode, ID3DBlob* psCode, ID3DBlob* artworkCode) {
  ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
  D3D_FEATURE_LEVEL level{};
  auto hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,&level,&context);
  if(FAILED(hr))hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,&level,&context);
  HR(hr,"visibility device");
  ComPtr<ID3D11VertexShader> vs;
  HR(device->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"visibility VS");
  D3D11_TEXTURE2D_DESC desc{};desc.Width=desc.Height=16;desc.MipLevels=desc.ArraySize=1;
  desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
  ComPtr<ID3D11Texture2D> target,staging,sceneTexture,artTexture;
  HR(device->CreateTexture2D(&desc,nullptr,&target),"visibility target");
  ComPtr<ID3D11RenderTargetView> rtv;HR(device->CreateRenderTargetView(target.Get(),nullptr,&rtv),"visibility RTV");
  desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
  HR(device->CreateTexture2D(&desc,nullptr,&staging),"visibility staging");
  desc.Width=desc.Height=1;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=0;
  HR(device->CreateTexture2D(&desc,nullptr,&sceneTexture),"visibility scene");
  const float white[]{1,1,1,1};D3D11_SUBRESOURCE_DATA art{white,sizeof(white),0};
  HR(device->CreateTexture2D(&desc,&art,&artTexture),"visibility art");
  ComPtr<ID3D11ShaderResourceView> sceneSRV,artSRV;
  HR(device->CreateShaderResourceView(sceneTexture.Get(),nullptr,&sceneSRV),"visibility scene SRV");
  HR(device->CreateShaderResourceView(artTexture.Get(),nullptr,&artSRV),"visibility art SRV");
  D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(Quad);bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
  ComPtr<ID3D11Buffer> cb;HR(device->CreateBuffer(&bd,nullptr,&cb),"visibility CB");
  D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
  sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
  ComPtr<ID3D11SamplerState> sampler;HR(device->CreateSamplerState(&sd,&sampler),"visibility sampler");
  D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
  ComPtr<ID3D11RasterizerState> raster;HR(device->CreateRasterizerState(&rd,&raster),"visibility raster");
  D3D11_VIEWPORT viewport{0,0,16,16,0,1};context->RSSetViewports(1,&viewport);context->RSSetState(raster.Get());
  context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);context->VSSetShader(vs.Get(),nullptr,0);
  context->VSSetConstantBuffers(0,1,cb.GetAddressOf());context->PSSetConstantBuffers(0,1,cb.GetAddressOf());
  context->PSSetSamplers(0,1,sampler.GetAddressOf());
  for(auto code:{psCode,artworkCode}) {
    if(!code)continue;
    ComPtr<ID3D11PixelShader> ps;HR(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&ps),"visibility PS");
    context->PSSetShader(ps.Get(),nullptr,0);
    context->UpdateSubresource(artTexture.Get(),0,nullptr,white,sizeof(white),0);
    Quad lastConstants{};
    auto render=[&](bool enabled,float encoding,float background,bool linearTarget=true,float coverageFloor=.25f,float shadowAttenuation=0.f) {
      ID3D11ShaderResourceView* none=nullptr;context->PSSetShaderResources(3,1,&none);
      const float scene[]{background,background,background,1};context->UpdateSubresource(sceneTexture.Get(),0,nullptr,scene,sizeof(scene),0);
      Quad q{};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.uvScale[0]=q.uvScale[1]=1;q.transform[1]=1;
      q.tint[0]=q.tint[1]=q.tint[2]=enabled ? 1.f : .1268f;q.tint[3]=.25f;q.params[0]=linearTarget ? 1.f : 0.f;q.params[1]=shadowAttenuation;
      q.sceneVisibility[0]=enabled?1.f+coverageFloor:0.f;q.sceneVisibility[1]=encoding;q.sceneVisibility[2]=q.sceneVisibility[3]=1.f/16;
      lastConstants=q;
      context->UpdateSubresource(cb.Get(),0,nullptr,&q,0,0);
      context->PSSetShaderResources(0,1,artSRV.GetAddressOf());context->PSSetShaderResources(3,1,sceneSRV.GetAddressOf());
      const float clear[4]{};context->ClearRenderTargetView(rtv.Get(),clear);context->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);context->Draw(4,0);
      context->OMSetRenderTargets(0,nullptr,nullptr);context->CopyResource(staging.Get(),target.Get());
      D3D11_MAPPED_SUBRESOURCE read{};HR(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&read),"visibility readback");
      const auto* p=reinterpret_cast<const float*>(static_cast<const unsigned char*>(read.pData)+8*read.RowPitch)+8*4;
      std::array<float,4> result{p[0],p[1],p[2],p[3]};context->Unmap(staging.Get(),0);return result;
    };
    auto disabled=render(false,0,0);
    if(std::abs(disabled[3]-.25f)>1e-5f || std::abs(disabled[0]-.0317f)>1e-5f)throw std::runtime_error("visibility disabled changed legacy artwork");
    auto missing=render(true,0,.0001f);
    if(missing[0]!=0 || missing[3]!=0)throw std::runtime_error("missing scene not transparent");
    for(bool linearTarget:{false,true}) {
      for(auto [background,factor]:std::array<std::pair<float,float>,3>{{{.0001f,.85f},{.00055f,.925f},{.005f,1.f}}}) {
        auto base=render(true,2,background,linearTarget,.75f);
        auto softened=render(true,2,background,linearTarget,.75f,.15f);
        for(int channel=0;channel<4;++channel)
          if(std::abs(softened[channel]-base[channel]*factor)>1e-5f)throw std::runtime_error("shadow attenuation must scale bounded premultiplied contribution");
      }
      if(render(false,0,.0001f,linearTarget,.75f,.15f)!=render(false,0,.0001f,linearTarget,.75f,0.f))
        throw std::runtime_error("shadow attenuation affected non-opt-in layer");
    }
    auto bright=render(true,2,1.f);
    if(std::abs(bright[3]-.25f)>1e-5f)throw std::runtime_error("bright scene lost authored coverage");
    auto encode=[](float x){return x<=.0031308f ? x*12.92f : 1.055f*std::pow(x,1.f/2.4f)-.055f;};
    auto decode=[](float x){return x<=.04045f ? x/12.92f : std::pow((x+.055f)/1.055f,2.4f);};
    const std::array<std::array<float,4>,4> inks{{{1,1,1,1},{0,0,0,1},{.8f,.1f,.02f,1},{.26f,.235f,.16f,.07f}}};
    const float black[]{0,0,0,1};context->UpdateSubresource(artTexture.Get(),0,nullptr,black,sizeof(black),0);
    auto baselineDirt=render(true,2,.0001f);
    if(std::abs(baselineDirt[3]-.0625f)>1e-5f)throw std::runtime_error("dark baseline must retain 25 percent of authored coverage before contrast limiting");
    auto authorDirt=render(true,2,.0001f,true,.75f);
    if(std::abs(authorDirt[3]-.1875f)>1e-5f)throw std::runtime_error("per-layer authored baseline ignored");
    for(auto ink:inks) {
      context->UpdateSubresource(artTexture.Get(),0,nullptr,ink.data(),sizeof(ink),0);
      for(float background:{0.f,.0001f,.0015f,.005f,.015f,.1f,1.f}) {
        auto linear=render(true,2,background);
        auto encoded=render(true,1,encode(background));
        for(int channel=0;channel<4;++channel)
          if(std::abs(linear[channel]-encoded[channel])>1e-5f)throw std::runtime_error("snapshot sRGB/linear mismatch");
        for(bool targetLinear:{false,true}) for(float floor:{.25f,.45f,.75f,1.f}) {
          auto value=render(true,2,background,targetLinear,floor);
          if(!(value[3]>0 && value[3]<=.25001f))throw std::runtime_error("baseline wear missing or authored alpha exceeded");
          for(int channel=0;channel<3;++channel) {
            float composite=value[channel]+(targetLinear?background:encode(background))*(1-value[3]);
            if(!targetLinear)composite=decode(composite);
            if(std::abs(composite-background)>background*.25f+.0008f+1e-5f)
              throw std::runtime_error("scene visibility exceeded per-channel linear contrast budget");
          }
        }
      }
    }
    auto expected=render(true,2,.005f,true,.75f);
    D3D11_TEXTURE2D_DESC studyDesc{};target->GetDesc(&studyDesc);studyDesc.BindFlags=0;
    std::array<float,16*16*4> background{};background.fill(.005f);
    D3D11_SUBRESOURCE_DATA studyData{background.data(),16*16,0};
    ComPtr<ID3D11Texture2D> studyScene;HR(device->CreateTexture2D(&studyDesc,&studyData,&studyScene),"study scene");
    CheckSceneStudy(device.Get(),context.Get(),studyScene.Get(),rtv.Get(),&lastConstants,sizeof(lastConstants),expected);
  }
  std::cout<<"PASS scene visibility: structural + artwork shaders, disabled legacy, missing transparent, retained dark wear, bright coverage, snapshot encoding agreement, per-channel contrast bounds for white/black/coloured wear on linear and encoded targets\n";
  return 0;
}

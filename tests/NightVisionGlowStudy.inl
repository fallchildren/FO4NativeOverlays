// Synthetic GPU tests of production glow entries/field, not an in-game visual
// or performance approval. Readback exists only in this test, never in runtime.
#include "../native/src/NightVisionGlowField.h"
#include "../native/src/PipelineState.h"
#include "../native/src/BloodFlow.h"
#include "../native/src/BloodAppearance.h"
#include "../native/src/BloodImpacts.h"
int CheckNightVisionGlow(ID3DBlob* vsCode,ID3DBlob* psCode,ID3DBlob* glowCode,ID3DBlob* maskCode,ID3DBlob* haloCode,
    const std::filesystem::path& authoredRoot={},ID3DBlob* artworkCode=nullptr,ID3DBlob* referenceCode=nullptr) {
  unsigned checks{};
  const auto check=[&](bool ok,const char* text) {
    ++checks;if(!ok)throw std::runtime_error(std::string("NV glow: ")+text);
  };
  ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
  auto hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context);
  if(FAILED(hr))hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context);
  HR(hr,"NV glow device");
  if(CheckGpuProfiling(device.Get(),context.Get()))throw std::runtime_error("GPU profiling fixture failed");
  ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps,glowPS,maskPS;
  HR(device->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs),"glow VS");
  const auto pixel=[&](ID3DBlob* code,ComPtr<ID3D11PixelShader>& target) {
    HR(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&target),"glow PS");
  };
  pixel(psCode,ps);pixel(glowCode,glowPS);pixel(maskCode,maskPS);
  const auto buffer=[&](UINT size) {
    D3D11_BUFFER_DESC d{};d.ByteWidth=size;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> b;HR(device->CreateBuffer(&d,nullptr,&b),"glow CB");return b;
  };
  auto quadCB=buffer(sizeof(Quad)),nvCB=buffer(sizeof(ovl::ShaderNightVisionConstants)),glowCB=buffer(sizeof(ovl::ShaderNightVisionGlowConstants)),envCB=buffer(sizeof(ovl::ShaderEnvironmentConstants));
  struct Texture {ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11ShaderResourceView> view;};
  using Colour=std::array<float,4>;
  const auto texture=[&](unsigned w,unsigned h,const std::vector<Colour>& colours) {
    D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
    d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_IMMUTABLE;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{colours.data(),w*16,0};Texture t;
    HR(device->CreateTexture2D(&d,&data,&t.texture),"glow texture");
    HR(device->CreateShaderResourceView(t.texture.Get(),nullptr,&t.view),"glow SRV");return t;
  };
  const auto read=[&](ID3D11Texture2D* source,unsigned mip=0) {
    D3D11_TEXTURE2D_DESC d{};source->GetDesc(&d);d.Width=std::max(1u,d.Width>>mip);d.Height=std::max(1u,d.Height>>mip);
    d.MipLevels=1;d.Usage=D3D11_USAGE_STAGING;d.BindFlags=d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;HR(device->CreateTexture2D(&d,nullptr,&staging),"glow readback");
    context->CopySubresourceRegion(staging.Get(),0,0,0,0,source,mip,nullptr);
    D3D11_MAPPED_SUBRESOURCE mapped{};HR(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"glow map");
    std::vector<Colour> values(d.Width*d.Height);
    for(unsigned y=0;y<d.Height;++y)for(unsigned x=0;x<d.Width;++x)for(unsigned c=0;c<4;++c) {
      const auto* row=static_cast<const unsigned char*>(mapped.pData)+y*mapped.RowPitch;
      values[y*d.Width+x][c]=d.Format==DXGI_FORMAT_R16G16B16A16_FLOAT?
        Decode(reinterpret_cast<const unsigned short*>(row)[x*4+c],10):reinterpret_cast<const float*>(row)[x*4+c];
    }
    context->Unmap(staging.Get(),0);return values;
  };
  auto white=texture(1,1,{{1,1,1,1}}),albedo=texture(1,1,{{.5f,.5f,.5f,1}}),clear=texture(1,1,{{.5f,.5f,.5f,0}});
  auto normal=texture(1,1,{{.5f,.5f,1,1}}),tilted=texture(1,1,{{1,.5f,1,1}}),material=texture(1,1,{{.3f,.5f,0,1}});
  std::vector<Colour> scenePixels(128*64),maskPixels(128*64);
  for(unsigned y=0;y<64;++y)for(unsigned x=0;x<128;++x) {
    float v=x<64?.6f:.1f;scenePixels[y*128+x]={v,v,v,1};maskPixels[y*128+x]={0,0,0,x<64?1.f:0.f};
  }
  auto scene=texture(128,64,scenePixels),mask=texture(128,64,maskPixels);
  Texture sourceAperture=white;std::vector<Texture*> structuralMasks;
  ovl::NightVisionGlowField field;
  check(!field.Ensure(device.Get(),0,0)&&field.bytes==0,"optional field respects budget");
  check(!field.Ensure(device.Get(),field.allocationBytes,1),"failed allocation is backoff limited");
  check(field.Ensure(device.Get(),field.allocationBytes,3)&&field.bytes==87384,"bounded production field allocated");
  D3D11_TEXTURE2D_DESC targetDesc{};targetDesc.Width=32;targetDesc.Height=16;targetDesc.MipLevels=targetDesc.ArraySize=1;
  targetDesc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;targetDesc.SampleDesc.Count=1;targetDesc.BindFlags=D3D11_BIND_RENDER_TARGET;
  ComPtr<ID3D11Texture2D> target;ComPtr<ID3D11RenderTargetView> targetView;
  HR(device->CreateTexture2D(&targetDesc,nullptr,&target),"glow material target");
  HR(device->CreateRenderTargetView(target.Get(),nullptr,&targetView),"glow material RTV");
  D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;
  ComPtr<ID3D11SamplerState> sampler;HR(device->CreateSamplerState(&sd,&sampler),"glow sampler");context->PSSetSamplers(0,1,sampler.GetAddressOf());
  D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
  ComPtr<ID3D11RasterizerState> raster;HR(device->CreateRasterizerState(&rd,&raster),"glow raster");context->RSSetState(raster.Get());
  D3D11_DEPTH_STENCIL_DESC dd{};ComPtr<ID3D11DepthStencilState> depth;HR(device->CreateDepthStencilState(&dd,&depth),"glow depth");context->OMSetDepthStencilState(depth.Get(),0);
  D3D11_BLEND_DESC bd{};auto& rt=bd.RenderTarget[0];rt.BlendEnable=TRUE;rt.SrcBlend=rt.SrcBlendAlpha=D3D11_BLEND_ZERO;
  rt.DestBlend=rt.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;rt.BlendOp=rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
  ComPtr<ID3D11BlendState> maskBlend;HR(device->CreateBlendState(&bd,&maskBlend),"glow mask blend");
  context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);context->VSSetShader(vs.Get(),nullptr,0);
  context->VSSetConstantBuffers(0,1,quadCB.GetAddressOf());context->PSSetConstantBuffers(0,1,quadCB.GetAddressOf());
  Quad q{};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.uvScale[0]=q.uvScale[1]=1;q.transform[1]=2;
  q.tint[0]=q.tint[1]=q.tint[2]=q.tint[3]=1;q.params[0]=1;q.params[3]=4;
  ovl::ShaderNightVisionConstants nv{};
  nv.tint[1]=nv.tint[3]=1;nv.grading[0]=nv.grading[1]=1;nv.control[0]=1;
  ovl::ShaderNightVisionGlowConstants glow{};glow.frame[0]=1.f/128;glow.frame[1]=1.f/64;
  struct MaskCandidate {ovl::Layer definition;Texture* image;bool loadedNormal;};
  std::vector<MaskCandidate> candidates;bool legacyMaskPolicy=false;
  const auto source=[&](bool coverLeft) {
    ovl::PipelineState saved(context.Get());
    ID3D11ShaderResourceView* none=nullptr;context->PSSetShaderResources(5,1,&none);
    context->OMSetRenderTargets(1,field.target.GetAddressOf(),nullptr);const float black[4]{};context->ClearRenderTargetView(field.target.Get(),black);
    D3D11_VIEWPORT viewport{0,0,128,64,0,1};context->RSSetViewports(1,&viewport);
    q.surface[0]=0;context->UpdateSubresource(quadCB.Get(),0,nullptr,&q,0,0);
    context->UpdateSubresource(nvCB.Get(),0,nullptr,&nv,0,0);context->PSSetConstantBuffers(2,1,nvCB.GetAddressOf());
    context->UpdateSubresource(glowCB.Get(),0,nullptr,&glow,0,0);context->PSSetConstantBuffers(3,1,glowCB.GetAddressOf());
    context->PSSetShaderResources(0,1,sourceAperture.view.GetAddressOf());context->PSSetShaderResources(3,1,scene.view.GetAddressOf());
    context->OMSetBlendState(nullptr,nullptr,~0u);context->PSSetShader(glowPS.Get(),nullptr,0);context->Draw(4,0);
    if(coverLeft) {
      context->OMSetBlendState(maskBlend.Get(),nullptr,~0u);context->PSSetShader(maskPS.Get(),nullptr,0);
      const auto cover=[&](Texture& image){context->PSSetShaderResources(0,1,image.view.GetAddressOf());context->Draw(4,0);};
      if(!candidates.empty()) {
        for(auto& c:candidates)if(c.loadedNormal &&
            (legacyMaskPolicy ? c.definition.blend==ovl::Blend::Normal : ovl::OccludesNightVisionSource(c.definition)))cover(*c.image);
      } else if(structuralMasks.empty())cover(mask);else for(auto* image:structuralMasks)cover(*image);
    }
    context->OMSetRenderTargets(0,nullptr,nullptr);context->GenerateMips(field.view.Get());field.valid=true;
  };
  // Reproduce the actual world -> offscreen extraction -> world sequence.
  // Extraction may not modify the world image or leak its shader/viewport/blend.
  nv.control[1]=1;
  context->UpdateSubresource(quadCB.Get(),0,nullptr,&q,0,0);
  context->UpdateSubresource(nvCB.Get(),0,nullptr,&nv,0,0);
  context->PSSetConstantBuffers(2,1,nvCB.GetAddressOf());
  context->PSSetShaderResources(0,1,white.view.GetAddressOf());
  context->PSSetShaderResources(3,1,scene.view.GetAddressOf());
  context->PSSetShader(ps.Get(),nullptr,0);
  context->OMSetRenderTargets(1,targetView.GetAddressOf(),nullptr);
  context->OMSetBlendState(nullptr,nullptr,~0u);
  D3D11_VIEWPORT worldViewport{0,0,32,16,0,1};context->RSSetViewports(1,&worldViewport);
  context->Draw(4,0);const auto worldBefore=read(target.Get());
  check(worldBefore[0][1]>.01f,"world NV actually rendered before isolation test");
  source(true);
  check(read(target.Get())==worldBefore,"offscreen extraction does not modify NV world pixels");
  context->Draw(4,0);
  check(read(target.Get())==worldBefore,"NV redraw after extraction is bit-identical without rebinding");
  nv.control[1]=0;
  source(false);auto regions=read(field.texture.Get(),6);
  check(regions.size()==2&&regions[0][1]>regions[1][1]*2,"regional brightness follows NV view");
  check(regions[0][0]<1e-5f&&regions[0][2]<1e-5f,"emission follows evaluated green tint");
  source(true);regions=read(field.texture.Get(),6);
  check(regions[0][1]<1e-5f&&regions[1][1]>.05f,"opaque coverage removes hidden bright scene before reduction");
  ovl::Layer glassLayer;glassLayer.glass.enabled=true;
  glassLayer.glass.dropletsMap="droplets.dds";glassLayer.glass.rivuletsMap="rivulets.dds";
  ovl::Layer rimLayer;rimLayer.normalMap="structural-normal.dds";
  candidates={{glassLayer,&sourceAperture,true},{rimLayer,&mask,true}};
  legacyMaskPolicy=true;source(true);regions=read(field.texture.Get(),6);
  check(regions[0][1]==0&&regions[1][1]==0,"legacy runtime-slot predicate erases emission through the glass itself");
  legacyMaskPolicy=false;source(true);regions=read(field.texture.Get(),6);
  check(regions[0][1]==0&&regions[1][1]>.05f,"rain-loaded glass is excluded while structural coverage still masks light");
  candidates.clear();
  nv.tint[0]=1;nv.tint[1]=0;source(false);regions=read(field.texture.Get(),6);
  check(regions[0][0]>.1f&&regions[0][1]<1e-5f,"source colour is not hard-coded green");
  nv.tint[0]=0;nv.tint[1]=1;
  nv.control[0]=0;source(false);regions=read(field.texture.Get(),6);
  check(regions[0][1]==0&&regions[1][1]==0,"disabled NV produces no emission source");
  nv.control[0]=1;nv.control[3]=1;
  const auto originalScene=scene;scene=texture(128,64,std::vector<Colour>(128*64,Colour{0,.2f,0,1}));
  source(false);regions=read(field.texture.Get(),6);
  check(std::abs(regions[0][1]-(.2f/(1.f+.2f*.7152f)))<.001f,"bootstrap source is not NV-graded twice");
  scene=originalScene;nv.control[3]=0;source(false);
  ovl::ShaderEnvironmentConstants env{};env.ambientGain[1]=7;env.ambientGain[3]=1; // isolate direct contribution, no artistic floor
  glow.control[0]=1;glow.control[1]=1;glow.control[2]=.5f;glow.control[3]=0;
  glow.emitters[0][0]=.35f;glow.emitters[1][0]=.65f;
  for(auto& e:glow.emitters){e[1]=.5f;e[2]=.12f;}glow.frame[2]=2;glow.frame[3]=1;
  unsigned outputWidth=32,outputHeight=16;
  const auto render=[&](Texture& base,Texture& normals) {
    context->OMSetRenderTargets(1,targetView.GetAddressOf(),nullptr);const float black[4]{};context->ClearRenderTargetView(targetView.Get(),black);
    D3D11_VIEWPORT viewport{0,0,float(outputWidth),float(outputHeight),0,1};context->RSSetViewports(1,&viewport);context->OMSetBlendState(nullptr,nullptr,~0u);context->PSSetShader(ps.Get(),nullptr,0);
    q.surface[0]=q.surface[1]=q.surface[3]=1;context->UpdateSubresource(quadCB.Get(),0,nullptr,&q,0,0);
    context->UpdateSubresource(envCB.Get(),0,nullptr,&env,0,0);context->PSSetConstantBuffers(1,1,envCB.GetAddressOf());
    ID3D11Buffer* none=nullptr;context->PSSetConstantBuffers(2,1,&none);
    context->UpdateSubresource(glowCB.Get(),0,nullptr,&glow,0,0);context->PSSetConstantBuffers(3,1,glowCB.GetAddressOf());
    context->PSSetShaderResources(0,1,base.view.GetAddressOf());context->PSSetShaderResources(1,1,normals.view.GetAddressOf());
    context->PSSetShaderResources(2,1,material.view.GetAddressOf());context->PSSetShaderResources(5,1,field.view.GetAddressOf());context->Draw(4,0);
    return read(target.Get());
  };
  // Late stock route: the RGBA8 copy already contains coloured NV. The
  // source-only constants must work without any replacement tint or grading.
  const auto savedNV=nv;
  nv={};nv.control[0]=nv.control[3]=1;
  Texture stock;
  D3D11_TEXTURE2D_DESC stockDesc{};stockDesc.Width=stockDesc.Height=stockDesc.MipLevels=stockDesc.ArraySize=1;
  stockDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;stockDesc.SampleDesc.Count=1;
  stockDesc.Usage=D3D11_USAGE_IMMUTABLE;stockDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
  const std::uint8_t redStock[]{128,0,0,255};D3D11_SUBRESOURCE_DATA stockData{redStock,sizeof(redStock),0};
  HR(device->CreateTexture2D(&stockDesc,&stockData,&stock.texture),"stock glow RGBA8 source");
  HR(device->CreateShaderResourceView(stock.texture.Get(),nullptr,&stock.view),"stock glow SRV");
  scene=stock;q.params[0]=0;
  const auto preStockExtraction=read(target.Get());
  source(false);regions=read(field.texture.Get(),6);
  const float redLinear=std::pow((128.f/255.f+.055f)/1.055f,2.4f);
  check(std::abs(regions[0][0]-redLinear/(1.f+redLinear*.2126f))<.001f &&
      regions[0][1]==0 && regions[0][2]==0,"stock RGBA8 source decoded once without regrading");
  check(read(target.Get())==preStockExtraction,"stock colour extraction leaves world pixels unchanged");
  const auto center=8*32+16;
  const auto stockLit=render(albedo,normal);
  glow.frame[3]=0;const auto stockUnlit=render(albedo,normal);
  check(stockLit[center][0]>stockUnlit[center][0]+.001f && stockLit[center][1]==stockUnlit[center][1] &&
      stockLit[center][2]==stockUnlit[center][2] && stockLit[center][3]==stockUnlit[center][3],
      "encoded frame gets stock red bleed only and retains coverage; zero NV strength removes glow");
  glow.frame[3]=1;scene=originalScene;q.params[0]=1;nv=savedNV;source(false);
  const auto lit=render(albedo,normal);
  check(lit[center][1]>.001f&&lit[center][0]<1e-5f&&lit[center][2]<1e-5f,"material receives NV diffuse light, not grading");
  check(lit[center][3]==1,"illumination preserves coverage");
  check(render(albedo,tilted)[center][1]<lit[center][1],"normal orientation changes illumination");
  check(render(clear,normal)[center][3]==0&&render(clear,normal)[center][1]==0,"transparent viewing aperture stays empty");
  env.ambientGain[1]=15;glow.control[1]=0;
  const auto rawSource=render(albedo,normal);const auto rawRegions=read(field.texture.Get(),6);
  const auto leftPixel=8*32+4,rightPixel=8*32+28;
  check(std::abs(rawSource[leftPixel][1]-rawRegions[0][1])<1e-6f &&
    std::abs(rawSource[rightPixel][1]-rawRegions[1][1])<1e-6f,"source view displays raw regions even at zero material gain");
  check(render(albedo,tilted)==rawSource,"raw source view is independent of normal response");
  check(render(clear,normal)[center][3]==0,"raw source view leaves viewing aperture transparent");
  env.ambientGain[3]=16;const auto boostedSource=render(albedo,normal);
  check(std::abs(boostedSource[leftPixel][1]-rawSource[leftPixel][1]*16)<1e-5f,"source diagnostic exposure is explicit, linear and independent of NV gain");
  env.ambientGain[3]=1;glow.control[0]=0;
  check(render(albedo,normal)[center][1]==0,"source view fails off with no bound field");
  glow.control[0]=1;glow.control[1]=1;env.ambientGain[1]=16;
  q.keyDirection[2]=1;
  for(unsigned ch=0;ch<3;++ch){q.keyColor[ch]=10;q.interiorAmbient[ch]=5;}
  check(render(albedo,normal)==lit,"isolated NV light excludes strong authored direct and ambient illumination");
  env.ambientGain[3]=16;const auto boostedLight=render(albedo,normal);
  check(std::abs(boostedLight[center][1]-lit[center][1]*16)<1e-5f,"light diagnostic exposure does not change production strength");
  glow.control[1]=0;check(render(albedo,normal)[center][1]==0,"isolated light is black with zero NV gain despite bright world lighting");
  glow.control[1]=1;glow.frame[3]=0;check(render(albedo,normal)[center][1]==0,"isolated light is black with NV off");
  glow.frame[3]=1;env.ambientGain[1]=7;env.ambientGain[3]=1;q.keyDirection[2]=0;
  for(unsigned ch=0;ch<3;++ch){q.keyColor[ch]=0;q.interiorAmbient[ch]=0;}
  const auto originalMaterial=material;
  std::vector<Colour> heights(64*128,Colour{.3f,.5f,0,1});
  for(unsigned y=64;y<128;++y)for(unsigned x=0;x<64;++x)heights[y*64+x]={0,0,1,1};
  material=texture(64,128,heights);q.params[3]=11;q.keyDirection[3]=.4f;q.fillDirection[3]=.2f;q.keyColor[3]=.06f;q.fillColor[3]=.032f;
  const auto flatHeight=render(albedo,normal);const auto shadowPixel=8*32+9;
  for(unsigned y=64;y<128;++y)for(unsigned x=22;x<27;++x)heights[y*64+x]={1,1,1,1};
  material=texture(64,128,heights);
  check(flatHeight[shadowPixel][1]>.001f&&render(albedo,normal)[shadowPixel][1]<flatHeight[shadowPixel][1]*.5f,"local height occluder attenuates central NV visibility ray");
  material=originalMaterial;q.params[3]=4;q.keyDirection[3]=q.fillDirection[3]=q.keyColor[3]=q.fillColor[3]=0;
  glow.control[1]=0;const auto zeroGain=render(albedo,normal);check(zeroGain[center][1]==0,"zero strength disables material term");
  glow.control[1]=1;glow.frame[3]=0;check(render(albedo,normal)==zeroGain,"NV off removes every extra pixel");
  glow.frame[3]=1;glow.control[0]=0;check(render(albedo,normal)==zeroGain,"disabled buffer preserves baseline");
  env.ambientGain[1]=0;const auto productionOff=render(albedo,normal);
  glow.control[0]=1;glow.control[1]=0;check(render(albedo,normal)==productionOff,"production artistic fill unchanged when glow disabled");
  {
    ovl::PipelineState state(context.Get());ID3D11ShaderResourceView* noView=nullptr;ID3D11Buffer* noBuffer=nullptr;
    context->PSSetShaderResources(5,1,&noView);context->PSSetConstantBuffers(3,1,&noBuffer);state.Restore();
    ComPtr<ID3D11ShaderResourceView> restoredView;ComPtr<ID3D11Buffer> restoredBuffer;
    context->PSGetShaderResources(5,1,restoredView.GetAddressOf());context->PSGetConstantBuffers(3,1,restoredBuffer.GetAddressOf());
    check(restoredView==field.view&&restoredBuffer==glowCB,"new SRV/CB slots are restored to the caller");
  }
  if(!authoredRoot.empty()) {
#include "NightVisionGlowAuthoredStudy.inl"
  }
  const auto expectedSample=read(field.texture.Get(),6);
  check(!field.QueueSample(device.Get(),context.Get(),15,77,4),"numeric diagnostic respects its staging budget");
  check(!field.QueueSample(device.Get(),context.Get(),16,77,4),"failed revision does not allocate every frame");
  check(field.QueueSample(device.Get(),context.Get(),16,78,4)&&field.bytes==field.allocationBytes+16,"one-shot diagnostic queues only a tiny regional copy");
  check(!field.QueueSample(device.Get(),context.Get(),16,79,4),"pending copy is not overwritten by another request");
  context->Flush(); // Test has no Present; production never flushes for this probe.
  ovl::NightVisionGlowField::Sample numeric;
  auto result=field.PollSample(context.Get(),4,numeric);
  for(unsigned spin=0;result==ovl::NightVisionGlowField::SamplePoll::Pending && spin<2000;++spin) {
    Sleep(1);result=field.PollSample(context.Get(),4,numeric);
  }
  check(result==ovl::NightVisionGlowField::SamplePoll::Ready && numeric.revision==78,"nonblocking diagnostic eventually yields its requested revision");
  bool sampleMatches=true;
  for(unsigned r=0;r<2;++r)for(unsigned ch=0;ch<4;++ch)sampleMatches &= std::abs(numeric.regions[r][ch]-expectedSample[r][ch])<1e-6f;
  check(sampleMatches,"diagnostic half-float decode matches independent GPU readback");
  check(!field.QueueSample(device.Get(),context.Get(),16,78,4),"completed revision is not sampled every frame");
  check(field.QueueSample(device.Get(),context.Get(),0,79,4),"retained staging needs no further allocation");
  field.ReleaseSample();
  check(field.bytes==field.allocationBytes && field.PollSample(context.Get(),4,numeric)==ovl::NightVisionGlowField::SamplePoll::Idle,"disabled diagnostic cancels and releases its staging");
  check(field.QueueSample(device.Get(),context.Get(),16,80,4),"new revision can request a new diagnostic");
  check(field.PollSample(context.Get(),7,numeric)==ovl::NightVisionGlowField::SamplePoll::Failed,"diagnostic has a finite timeout without a wait");
  field.ReleaseSample();
#include "NightVisionToneStudy.inl"
  field.Invalidate();check(!field.valid,"stale source explicitly invalidated");field.Reset();
  check(field.bytes==0&&!field.texture&&!field.view&&!field.target,"field reset releases owned resources");
  if(haloCode) {
#include "NightVisionHaloStudy.inl"
  }
  auto structuralPixel=ps;if(artworkCode)pixel(artworkCode,ps);
#include "BloodFlowStudy.inl"
  ps=structuralPixel;
#include "ArtworkStudy.inl"
  std::cout<<"PASS NV glow: "<<checks<<" GPU checks (synthetic only)\n";return 0;
}

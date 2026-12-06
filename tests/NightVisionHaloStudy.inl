// Included inside the GPU study. Exercise production source + mask + optical
// field + composite, not a pre-populated bright texture. Synthetic only.
{
  const auto savedNV=nv;
  ovl::NightVisionHaloField bright;
  check(!bright.Ensure(device.Get(),0,0),"optical source obeys resident budget");
  check(bright.Ensure(device.Get(),bright.allocationBytes,3)&&bright.bytes==1048576,"independent optical field allocates one bounded MiB");
  D3D11_TEXTURE2D_DESC desc{};bright.texture->GetDesc(&desc);
  check(desc.Width==512&&desc.Height==256&&desc.MipLevels==1,"optical field is spatial, not regional irradiance mips");
  context->OMSetRenderTargets(0,nullptr,nullptr);targetView.Reset();target.Reset();targetDesc.Width=32;targetDesc.Height=16;
  HR(device->CreateTexture2D(&targetDesc,nullptr,&target),"halo output");
  HR(device->CreateRenderTargetView(target.Get(),nullptr,&targetView),"halo RTV");
  q={};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.uvScale[0]=q.uvScale[1]=1;q.transform[1]=2;q.tint[3]=1;q.params[0]=1;
  nv={};nv.control[0]=1;nv.control[3]=1; // already graded input: no double grading
  nv.tint[1]=nv.tint[3]=1;nv.grading[0]=nv.grading[1]=1;
  std::vector<Colour> points(512*256,Colour{0,0,0,1});
  for(unsigned y=112;y<144;++y)for(unsigned x=240;x<272;++x)points[y*512+x]={0,.8f,0,1};
  auto sceneInput=texture(512,256,points),opaque=texture(1,1,{{0,0,0,1}});
  const auto extract=[&](Texture& input,float threshold=.2f,bool cover=false,Texture* aperture=nullptr) {
    ovl::PipelineState saved(context.Get());ID3D11ShaderResourceView* none=nullptr;context->PSSetShaderResources(5,1,&none);
    context->OMSetRenderTargets(1,bright.target.GetAddressOf(),nullptr);const float black[4]{};context->ClearRenderTargetView(bright.target.Get(),black);
    D3D11_VIEWPORT viewport{0,0,512,256,0,1};context->RSSetViewports(1,&viewport);
    q.surface[0]=0;context->UpdateSubresource(quadCB.Get(),0,nullptr,&q,0,0);
    context->UpdateSubresource(nvCB.Get(),0,nullptr,&nv,0,0);context->PSSetConstantBuffers(2,1,nvCB.GetAddressOf());
    glow={};glow.control[0]=2;glow.control[2]=threshold;glow.control[3]=.06f;glow.frame[0]=1.f/512;glow.frame[1]=1.f/256;
    context->UpdateSubresource(glowCB.Get(),0,nullptr,&glow,0,0);context->PSSetConstantBuffers(3,1,glowCB.GetAddressOf());
    context->PSSetShaderResources(0,1,(aperture?aperture->view:white.view).GetAddressOf());context->PSSetShaderResources(3,1,input.view.GetAddressOf());
    context->OMSetBlendState(nullptr,nullptr,~0u);context->PSSetShader(glowPS.Get(),nullptr,0);context->Draw(4,0);
    if(cover){context->OMSetBlendState(maskBlend.Get(),nullptr,~0u);context->PSSetShader(maskPS.Get(),nullptr,0);context->PSSetShaderResources(0,1,opaque.view.GetAddressOf());context->Draw(4,0);}
    context->OMSetRenderTargets(0,nullptr,nullptr);bright.valid=true;
  };
  extract(sceneInput);const auto energy=read(bright.texture.Get());
  const float expected=.8f-.2f;
  check(std::abs(energy[128*512+256][1]-expected)<.001f,"optical source preserves uncompressed thresholded scene energy");
  check(energy[0][1]==0,"dark input generates no optical energy");
  ComPtr<ID3D11PixelShader> halo;pixel(haloCode,halo);
  D3D11_BLEND_DESC additive{};auto& a=additive.RenderTarget[0];a.BlendEnable=TRUE;
  a.SrcBlend=a.DestBlend=D3D11_BLEND_ONE;a.SrcBlendAlpha=D3D11_BLEND_ZERO;a.DestBlendAlpha=D3D11_BLEND_ONE;
  a.BlendOp=a.BlendOpAlpha=D3D11_BLEND_OP_ADD;a.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
  ComPtr<ID3D11BlendState> add;HR(device->CreateBlendState(&additive,&add),"halo blend");
  const auto drawHalo=[&](float strength,float active=1.f) {
    context->OMSetRenderTargets(1,targetView.GetAddressOf(),nullptr);const float bg[]{.12f,.23f,.34f,.6f};context->ClearRenderTargetView(targetView.Get(),bg);
    D3D11_VIEWPORT viewport{0,0,32,16,0,1};context->RSSetViewports(1,&viewport);
    context->OMSetBlendState(add.Get(),nullptr,~0u);context->PSSetShader(halo.Get(),nullptr,0);
    context->UpdateSubresource(quadCB.Get(),0,nullptr,&q,0,0);context->PSSetShaderResources(5,1,bright.view.GetAddressOf());
    glow={};glow.control[0]=strength;glow.control[1]=.06f;glow.frame[2]=2;glow.frame[3]=active;
    context->UpdateSubresource(glowCB.Get(),0,nullptr,&glow,0,0);context->PSSetConstantBuffers(3,1,glowCB.GetAddressOf());context->Draw(4,0);return read(target.Get());
  };
  const auto baseline=drawHalo(0),optical=drawHalo(.25f);
  check(optical[8*32+17][1]>baseline[8*32+17][1],"real optical source blurs beyond its bright footprint into a dark rim pixel");
  check(optical[0]==baseline[0],"halo leaves distant pixels unchanged");
  bool intact=true;for(unsigned n=0;n<optical.size();++n)intact &= optical[n][0]==baseline[n][0]&&optical[n][2]==baseline[n][2]&&optical[n][3]==baseline[n][3];
  check(intact,"additive halo preserves background colour channels and alpha");
  const auto entering=drawHalo(.25f,.5f);
  check(std::abs((entering[8*32+17][1]-baseline[8*32+17][1])-.5f*(optical[8*32+17][1]-baseline[8*32+17][1]))<1e-6f,"optical halo follows native camera fade without changing world background");
  const auto boosted=drawHalo(.25f*16.f);
  check(std::abs((boosted[8*32+17][1]-baseline[8*32+17][1])-16.f*(optical[8*32+17][1]-baseline[8*32+17][1]))<1e-5f && boosted[8*32+17][3]==baseline[8*32+17][3],"optical-only diagnostic boost is linear and preserves alpha");
  check(drawHalo(.25f,0)==baseline,"NV off removes optical composite exactly");
  extract(sceneInput,1.f);check(drawHalo(.25f)==baseline,"threshold rejects dim source before composite");
  extract(sceneInput,.2f,true);check(read(bright.texture.Get())[128*512+256][1]==0,"structural coverage removes optical source behind helmet");
  extract(sceneInput,.2f,false,&clear);check(drawHalo(.25f)==baseline,"transparent aperture mask prevents optical emission");
  nv.control[0]=0;extract(sceneInput);check(drawHalo(.25f)==baseline,"NV off prevents optical source generation");nv.control[0]=1;
  // Four scene samples contribute to this source pixel. Only one is lit: its
  // average is below the knee, but threshold-before-average must retain it.
  std::vector<Colour> tiny(1024*512,Colour{0,0,0,1});tiny[256*1024+512]={0,.6f,0,1};auto smallInput=texture(1024,512,tiny);
  extract(smallInput);const auto smallEnergy=read(bright.texture.Get());
  check(.6f*.25f*.7152f<.2f-.06f,"small-source fixture would be erased by threshold-after-average");
  check(smallEnergy[128*512+256][1]>.05f,"small highlight survives threshold BEFORE reduction");
  // Equal phosphor-channel amplitudes must survive the same cutoff. Rec.709
  // weighting previously eliminated red/blue while green passed.
  for(unsigned channel=0;channel<3;++channel) {
    Colour colour{0,0,0,1};colour[channel]=.35f;
    auto phosphor=texture(1,1,{colour});extract(phosphor);const auto coloured=read(bright.texture.Get());
    const auto value=coloured[128*512+256];
    check(std::abs(value[channel]-.15f)<.001f,"red green and blue NV signals survive identical optical threshold");
    bool originalHue=true;for(unsigned c=0;c<3;++c)if(c!=channel)originalHue &= value[c]==0;
    check(originalHue,"optical cutoff preserves phosphor hue without invented green");
  }
  bright.Invalidate();check(!bright.valid,"optical source cannot remain valid across failed/hidden frames");bright.Reset();
  check(bright.bytes==0&&!bright.texture&&!bright.view&&!bright.target,"optical field reset releases its budget");nv=savedNV;
}

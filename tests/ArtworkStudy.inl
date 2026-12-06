// Included in the offscreen fixture after the lighting/blood cases. Compares
// actual pixels with pre-change bytecode when --shader-reference is supplied.
  if(artworkCode) {
    ComPtr<ID3D11PixelShader> artwork,reference;pixel(artworkCode,artwork);pixel(referenceCode?referenceCode:psCode,reference);
    D3D11_TEXTURE2D_DESC desc{};desc.Width=96;desc.Height=64;desc.MipLevels=desc.ArraySize=1;desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
    desc.SampleDesc.Count=1;desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> output;ComPtr<ID3D11RenderTargetView> view;
    HR(device->CreateTexture2D(&desc,nullptr,&output),"artwork target");HR(device->CreateRenderTargetView(output.Get(),nullptr,&view),"artwork target view");
    std::vector<Colour> pixels(96*64);
    for(unsigned y=0;y<64;++y)for(unsigned x=0;x<96;++x)pixels[y*96+x]={.2f+.6f*x/95,.1f+.6f*y/63,.5f,x<16?0.f:float((x+y)%11)/10};
    auto input=texture(96,64,pixels);D3D11_SAMPLER_DESC samp{};samp.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;samp.AddressU=samp.AddressV=samp.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;samp.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;HR(device->CreateSamplerState(&samp,&sampler),"artwork sampler");
    const auto render=[&](ID3D11PixelShader* shader,const Quad& q) {
      const float zero[4]{};context->ClearRenderTargetView(view.Get(),zero);context->OMSetRenderTargets(1,view.GetAddressOf(),nullptr);context->OMSetBlendState(nullptr,nullptr,~0u);
      D3D11_VIEWPORT vp{0,0,96,64,0,1};context->RSSetViewports(1,&vp);context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
      context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(shader,nullptr,0);context->UpdateSubresource(quadCB.Get(),0,nullptr,&q,0,0);
      context->VSSetConstantBuffers(0,1,quadCB.GetAddressOf());context->PSSetConstantBuffers(0,1,quadCB.GetAddressOf());
      ID3D11Buffer* none[3]{};context->PSSetConstantBuffers(1,3,none);context->PSSetShaderResources(0,1,input.view.GetAddressOf());context->PSSetSamplers(0,1,sampler.GetAddressOf());
      context->Draw(4,0);context->OMSetRenderTargets(0,nullptr,nullptr);return read(output.Get());
    };
    for(unsigned fx=0;fx<8;++fx)for(bool linear:{false,true})for(float film:{-1.f,0.f,.02f,.35f}) {
      Quad q{};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.uvScale[0]=q.uvScale[1]=1;q.transform[1]=1.5f;
      q.tint[0]=.8f;q.tint[1]=.9f;q.tint[2]=.7f;q.tint[3]=.6f;q.params[0]=linear;q.params[2]=1;
      q.scriptParams[0]=.4f;q.scriptParams[1]=.8f;q.scriptParams[2]=.6f;q.timing[0]=3.7f;q.timing[3]=float(fx);
      q.breathing[0]=film;q.breathing[1]=.08f;q.breathing[2]=film>=0?1.f:0.f;q.breathing[3]=.3f;
      const auto baseline=render(reference.Get(),q),specialized=render(artwork.Get(),q);float error=0;
      for(unsigned n=0;n<baseline.size();++n)for(unsigned c=0;c<4;++c)error=std::max(error,std::abs(baseline[n][c]-specialized[n][c]));
      check(error<2e-5f,"specialized artwork matches original pixel output across legacy effects, output encodings and condensation levels");
    }
    if(!authoredRoot.empty())for(const char* name:{"glass-condensation.dds","glass-grime.dds","glass-cracks.dds"}) {
      ComPtr<ID3D11Resource> resource;Texture authored;HR(DirectX::CreateDDSTextureFromFile(device.Get(),(authoredRoot/"ranger-interior"/name).c_str(),&resource,&authored.view),"actual artwork DDS");
      HR(resource.As(&authored.texture),"actual artwork texture");input=authored;
      Quad q{};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.uvScale[0]=q.uvScale[1]=1;q.transform[1]=1.5f;q.tint[0]=q.tint[1]=q.tint[2]=.14f;q.tint[3]=.7f;q.params[0]=1;
      const auto baseline=render(reference.Get(),q),specialized=render(artwork.Get(),q);float error=0;
      for(unsigned n=0;n<baseline.size();++n)for(unsigned c=0;c<4;++c)error=std::max(error,std::abs(baseline[n][c]-specialized[n][c]));
      check(error<2e-5f,"actual shipped artwork preserves pre-change RGBA output");
    }
  }

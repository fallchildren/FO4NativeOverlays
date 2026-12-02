// Included by the private height integration harness after full-frame rendering.
// Exercises actual production HLSL, synthetic heights and real material DDS.
{
  ComPtr<ID3D11Texture2D> probeTarget,probeRead;
  D3D11_TEXTURE2D_DESC pd{};pd.Width=pd.Height=16;pd.MipLevels=pd.ArraySize=1;pd.SampleDesc.Count=1;pd.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;pd.BindFlags=D3D11_BIND_RENDER_TARGET;
  HR(device->CreateTexture2D(&pd,nullptr,&probeTarget),"height target");
  ComPtr<ID3D11RenderTargetView> probeRTV;HR(device->CreateRenderTargetView(probeTarget.Get(),nullptr,&probeRTV),"height RTV");
  pd.BindFlags=0;pd.Usage=D3D11_USAGE_STAGING;pd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
  HR(device->CreateTexture2D(&pd,nullptr,&probeRead),"height readback");
  D3D11_VIEWPORT tiny{0,0,1,1,0,1};context->RSSetViewports(1,&tiny);
  context->OMSetBlendState(nullptr,nullptr,~0u);
  auto readPixel=[&](){
    context->OMSetRenderTargets(0,nullptr,nullptr);context->CopyResource(probeRead.Get(),probeTarget.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};HR(context->Map(probeRead.Get(),0,D3D11_MAP_READ,0,&mapped),"height map");
    float result=*static_cast<const float*>(mapped.pData);context->Unmap(probeRead.Get(),0);return result;
  };
  auto probeCode=Compile(source+"\nfloat4 HeightProbePS(VSOut i):SV_TARGET { float v=MaterialDirectionalVisibility(i.uv,fillDirection.xyz);return float4(v,v,v,1); }\n","HeightProbePS","ps_5_0");
  ComPtr<ID3D11PixelShader> probePS;HR(device->CreatePixelShader(probeCode->GetBufferPointer(),probeCode->GetBufferSize(),nullptr,&probePS),"height PS");
  context->PSSetShader(probePS.Get(),nullptr,0);
  unsigned probes=0;
  for(unsigned kind=0;kind<3;++kind){
    // kind 0=flat, 1=step at U=.5, 2=unavailable receivers/blockers.
    std::vector<unsigned char> data(32*64*4,0);
    for(unsigned y=32;y<64;++y)for(unsigned x=0;x<32;++x){
      auto at=(y*32+x)*4;unsigned h=kind==1&&x>=16?32768:0;
      data[at]=h>>8;data[at+1]=h&255;data[at+2]=kind==2?0:255;data[at+3]=255;
    }
    D3D11_TEXTURE2D_DESC td{};td.Width=32;td.Height=64;td.MipLevels=td.ArraySize=1;td.SampleDesc.Count=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{data.data(),32*4,0};ComPtr<ID3D11Texture2D> texture;
    HR(device->CreateTexture2D(&td,&init,&texture),"synthetic height texture");
    ComPtr<ID3D11ShaderResourceView> view;HR(device->CreateShaderResourceView(texture.Get(),nullptr,&view),"synthetic height view");
    for(unsigned test=0;test<9;++test){
      Quad q{};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.transform[1]=1;q.params[3]=11;
      q.uvOffset[0]=.25f;q.uvOffset[1]=.5f;
      q.keyDirection[3]=q.fillDirection[3]=.032f;q.keyColor[3]=.06f;q.fillColor[3]=.032f;
      q.fillDirection[0]=1;float expected=kind==1?0.f:1.f;
      ovl::ShaderEnvironmentConstants env{};
      if(test==1){q.fillDirection[0]=-1;expected=1;}
      if(test==2){q.fillDirection[0]=0;q.fillDirection[2]=1;expected=1;}
      if(test==3){env.ambientGain[2]=8;expected=1;}
      if(test==4){q.params[3]=3;expected=1;}
      if(test==5){q.uvOffset[0]=-.1f;expected=1;}
      if(test==6){q.fillDirection[0]=0;expected=1;}
      if(test==7){q.keyDirection[3]=0;expected=1;}
      if(test==8){q.transform[0]=3.14159265359f*.5f;q.fillDirection[0]=0;q.fillDirection[1]=1;}
      uploadEnv(&env);context->PSSetShaderResources(2,1,view.GetAddressOf());
      context->OMSetRenderTargets(1,probeRTV.GetAddressOf(),nullptr);draw(q);float actual=readPixel();
      if(!std::isfinite(actual)||std::abs(actual-expected)>1e-5f)throw std::runtime_error("analytic height shadow probe failed kind="+std::to_string(kind)+" case="+std::to_string(test)+" actual="+std::to_string(actual));
      ++probes;
    }
  }
  std::cout<<"PASS: "<<probes<<" actual-HLSL analytic height probes: flat/step/missing, direction, roll, off, ordinary mode, outside UV, zero light, invalid scale\n";
  for(unsigned p=0;p<2;++p){
    auto visibility=references[p][0];auto visibilityOriginal=originals[p];
__HEIGHT_MATERIAL_SCENE_TESTS__
  }
}

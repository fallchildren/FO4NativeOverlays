// Included inside check_shader_d3d main, sharing the real DDS/renderer fixture.

    if(browVisibilityStudy) {
      // Production t2 atlas AND production t3 scene source together. Synthetic lighting, not game calibration.
      size_t brow=0;while(brow<definition.layers.size()&&!definition.layers[brow].directionalVisibility.enabled)++brow;
      if(brow==definition.layers.size())throw std::runtime_error("missing brow atlas definition");
      auto visibility=maps[brow].material;
      ovl::MaterialProjection rest{{1.f/std::tan(40.f*3.14159265359f/180.f),0},{0,0},true};
      rest.scale[1]=rest.scale[0]*float(W)/H;
      ovl::ShaderEnvironmentConstants room{};room.control[0]=1;room.control[1]=1;room.ambientGain[0]=.8f;
      for(unsigned c=0;c<3;++c){room.viewToWorld[c][c]=1;room.ambient[c][3]=.08f;}
      room.lightPosition[0][3]=200;room.lightFalloff[0][1]=1;room.lightFalloff[0][2]=1;
      for(unsigned c=0;c<4;++c)room.lightColor[0][c]=1;
      ComPtr<ID3D11PixelShader> installedPixel;
      auto installedCode=Compile(Read(fixtureRoot/"baseline-layer.hlsl"),"PSMain","ps_5_0");
      HR(device->CreatePixelShader(installedCode->GetBufferPointer(),installedCode->GetBufferSize(),nullptr,&installedPixel),"installed control PS");
      auto frame=[&](const std::string& name,int mode,ID3D11PixelShader* overridePixel=nullptr,const ovl::MaterialProjection* projection=nullptr,bool follow=true) {
        ovl::MaterialDiagnosticControl off;off.enabled=true;off.directionalVisibilityOff=true;off.logLights=false;
        std::copy_n("fixture",8,off.owner.begin());
        render(colours[0],0,0,true,overridePixel,.10757f,1.f,nullptr,nullptr,&room,mode==0?&off:nullptr,projection?projection:&rest,follow,false,mode==0?1:(mode==1?0:mode));save(name);
      };
      auto direction=[&](float x,float y,float z){const float length=std::sqrt(x*x+y*y+z*z);room.lightPosition[0][0]=x*80/length;room.lightPosition[0][1]=y*80/length;room.lightPosition[0][2]=z*80/length;};
      direction(-.602f,.201f,.773f);
      frame("left-installed-control",3,installedPixel.Get());frame("left-original-current",3);frame("left-off",0);frame("left-neutral",2);frame("left-on",1);
      direction(.602f,.201f,.773f);frame("right-off",0);frame("right-on",1);
      direction(.351f,-.652f,.672f);frame("lower-off",0);frame("lower-on",1);
      direction(-.902f,.1f,.421f);frame("grazing-off",0);frame("grazing-on",1);
      direction(-.602f,.201f,.773f);
      frame("rest-locked-on",1,nullptr,&rest,false);frame("rest-follow-on",1);
      ovl::MaterialProjection aimed=rest;aimed.scale[0]*=1.35f;aimed.scale[1]*=1.35f;
      frame("aimed-off",0,nullptr,&aimed);frame("aimed-on",1,nullptr,&aimed);frame("release-on",1);
      room.control[1]=0;frame("ambient-off",0);frame("ambient-on",1);
      for(auto& channel:room.ambient)std::fill_n(channel,4,0.f);
      frame("black-off",0);frame("black-on",1);
      std::cout<<"PASS: real DDS contact study rendered at 2560x1440; normal/neutral, 4 light directions, rest/aim/release, ambient-only and black controls; NO game calibration or cost claim\n";

      // Direct test of actual HLSL lookup against independent CPU evaluation.
      ComPtr<ID3D11Texture2D> probeTarget,probeRead;
      D3D11_TEXTURE2D_DESC pd{};pd.Width=pd.Height=16;pd.MipLevels=pd.ArraySize=1;pd.SampleDesc.Count=1;
      pd.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;pd.BindFlags=D3D11_BIND_RENDER_TARGET;
      HR(device->CreateTexture2D(&pd,nullptr,&probeTarget),"probe target");
      ComPtr<ID3D11RenderTargetView> probeRTV;HR(device->CreateRenderTargetView(probeTarget.Get(),nullptr,&probeRTV),"probe RTV");
      pd.BindFlags=0;pd.Usage=D3D11_USAGE_STAGING;pd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
      HR(device->CreateTexture2D(&pd,nullptr,&probeRead),"probe readback");
      auto probeCode=Compile(source+"\nfloat4 ContactProbePS(VSOut i):SV_TARGET { float v=MaterialDirectionalVisibility(i.uv,keyDirection.xyz); return float4(v,v,v,1); }\n","ContactProbePS","ps_5_0");
      ComPtr<ID3D11PixelShader> probePS;HR(device->CreatePixelShader(probeCode->GetBufferPointer(),probeCode->GetBufferSize(),nullptr,&probePS),"probe PS");
      D3D11_VIEWPORT tiny{0,0,1,1,0,1};context->RSSetViewports(1,&tiny);
      context->OMSetBlendState(nullptr,nullptr,~0u);context->PSSetShader(probePS.Get(),nullptr,0);
      const auto bytes=Read(fixtureRoot/"probe-cases.bin");
      if(bytes.size()%40)throw std::runtime_error("invalid probe record size");
      unsigned probes=0;
      for(size_t at=0;at<bytes.size();at+=40) {
        float value[10];std::memcpy(value,bytes.data()+at,40);
        Quad q{};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.transform[1]=1;q.transform[0]=value[5];
        q.uvOffset[0]=value[0];q.uvOffset[1]=value[1];std::copy_n(value+2,3,q.keyDirection);
        q.surface[0]=q.surface[3]=1;q.params[3]=3;
        ovl::DirectionalVisibility dv;dv.enabled=value[7]>.5f;dv.roi[0]=.28f;dv.roi[1]=0;dv.roi[2]=.42f;dv.roi[3]=.13f;ovl::ConfigureDirectionalVisibility(q,dv);
        ID3D11ShaderResourceView* field=value[8]==1?visibilityNeutral.Get():(value[8]==2?nullptr:visibility.Get());
        context->PSSetShaderResources(2,1,&field);context->OMSetRenderTargets(1,probeRTV.GetAddressOf(),nullptr);draw(q);
        context->OMSetRenderTargets(0,nullptr,nullptr);context->CopyResource(probeRead.Get(),probeTarget.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};HR(context->Map(probeRead.Get(),0,D3D11_MAP_READ,0,&mapped),"probe map");
        const float actual=*static_cast<const float*>(mapped.pData);context->Unmap(probeRead.Get(),0);
        if(!std::isfinite(actual)||std::abs(actual-value[6])>.00015f) {
          std::cerr<<"probe "<<probes<<" uv="<<value[0]<<","<<value[1]<<" expected="<<value[6]<<" actual="<<actual<<"\n";
          throw std::runtime_error("actual HLSL differs from CPU geometry visibility");
        }
        ++probes;
      }
      std::cout<<"PASS: "<<probes<<" actual-HLSL / independent CPU visibility probes, including angular interpolation, roll, seams, missing/neutral data and outside ROI\n";

      // Compare material-channel filtering, including fractional and odd mips,
      // against the original single-texture sampler. Sampling precision is not
      // a byte-identity claim; the source material mip rectangles ARE exact.
      auto materialCode=Compile(source+"\nfloat4 MaterialProbePS(VSOut i):SV_TARGET { return MaterialDataAt(i.uv); }\n","MaterialProbePS","ps_5_0");
      ComPtr<ID3D11PixelShader> materialPS;HR(device->CreatePixelShader(materialCode->GetBufferPointer(),materialCode->GetBufferSize(),nullptr,&materialPS),"material probe PS");
      context->PSSetShader(materialPS.Get(),nullptr,0);
      D3D11_VIEWPORT materialViewport{0,0,16,16,0,1};context->RSSetViewports(1,&materialViewport);
      float maxMaterialError=0;unsigned materialProbes=0;float worstSpan=0,worstOrigin=0,worstBefore=0,worstAfter=0;
      for(float span:{.01f,.5f,1.f,2.f,8.f,32.f})for(float origin:{-.2f,0.f,.9f}) {
        std::vector<float> reference(16*16*4);
        for(unsigned atlas=0;atlas<2;++atlas) {
          Quad q{};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.transform[1]=1;q.params[3]=atlas?7:3;
          q.uvScale[0]=q.uvScale[1]=span;q.uvOffset[0]=q.uvOffset[1]=origin;
          auto* mat=atlas?visibility.Get():visibilityOriginal.Get();context->PSSetShaderResources(2,1,&mat);
          context->OMSetRenderTargets(1,probeRTV.GetAddressOf(),nullptr);draw(q);context->OMSetRenderTargets(0,nullptr,nullptr);
          context->CopyResource(probeRead.Get(),probeTarget.Get());D3D11_MAPPED_SUBRESOURCE read{};HR(context->Map(probeRead.Get(),0,D3D11_MAP_READ,0,&read),"material probe map");
          for(unsigned y=0;y<16;++y){auto row=reinterpret_cast<const float*>(static_cast<const unsigned char*>(read.pData)+y*read.RowPitch);
            for(unsigned x=0;x<16*4;++x){auto at=y*16*4+x;if(!atlas)reference[at]=row[x];else {if(!std::isfinite(row[x]))throw std::runtime_error("nonfinite material atlas sample");float error=std::abs(reference[at]-row[x]);if(error>maxMaterialError){maxMaterialError=error;worstSpan=span;worstOrigin=origin;worstBefore=reference[at];worstAfter=row[x];}}}}
          context->Unmap(probeRead.Get(),0);
        }
        ++materialProbes;
      }
      if(maxMaterialError>0.004f){
        std::cerr<<"material error "<<maxMaterialError<<" span="<<worstSpan<<" origin="<<worstOrigin<<" before="<<worstBefore<<" after="<<worstAfter<<"\n";
        throw std::runtime_error("material atlas sampling exceeded one UNORM byte");
      }
      std::cout<<"PASS: "<<materialProbes<<" material mip/clamp comparisons; max linear channel error="<<maxMaterialError<<" (not exact sampler identity)\n";
      context->RSSetViewports(1,&tiny);
      // A forward reflected ray still sees the clean scene while t2 carries
      // geometry. This explicitly rejects the private prototype's t3 tradeoff.
      auto sceneCode=Compile(source+"\nfloat4 SceneProbePS(VSOut i):SV_TARGET { return MaterialSceneRadiance(float3(0,0,-1),0.2); }\n","SceneProbePS","ps_5_0");
      ComPtr<ID3D11PixelShader> scenePS;HR(device->CreatePixelShader(sceneCode->GetBufferPointer(),sceneCode->GetBufferSize(),nullptr,&scenePS),"scene probe PS");
      context->PSSetShader(scenePS.Get(),nullptr,0);
      float sceneValues[2]{};
      for(unsigned atlas=0;atlas<2;++atlas) {
        Quad q{};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.transform[1]=1;q.params[3]=atlas?7:3;
        q.scene[0]=1.f/W;q.scene[1]=1.f/H;q.scene[2]=1;q.glass[1]=rest.scale[0];q.glass[2]=rest.scale[1];
        context->PSSetShaderResources(3,1,materialScene.view.GetAddressOf());
        auto* mat=atlas?visibility.Get():visibilityOriginal.Get();context->PSSetShaderResources(2,1,&mat);
        context->OMSetRenderTargets(1,probeRTV.GetAddressOf(),nullptr);draw(q);context->OMSetRenderTargets(0,nullptr,nullptr);
        context->CopyResource(probeRead.Get(),probeTarget.Get());D3D11_MAPPED_SUBRESOURCE read{};HR(context->Map(probeRead.Get(),0,D3D11_MAP_READ,0,&read),"scene probe map");
        sceneValues[atlas]=*static_cast<const float*>(read.pData);context->Unmap(probeRead.Get(),0);
      }
      if(sceneValues[0]<=0 || sceneValues[0]!=sceneValues[1])throw std::runtime_error("geometry displaced or changed forward scene radiance");
      std::cout<<"PASS: forward material scene radiance is nonzero and identical with geometry atlas on t2; t3 preserved\n";
      return 0;
    }

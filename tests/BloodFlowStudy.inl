// Included in the GPU study: production blood constant setup + PSMain.
// This proves signal/colour/motion, not in-game artistic approval.
{
  const auto savedQ=q;const auto savedNV=nv;
  ovl::Layer blood; blood.blood.enabled=blood.blood.flow=true;
  blood.blood.maxOpacity=.8f; blood.blood.flowMap="rain-rivulets.dds";
  auto emptyBlood=texture(1,1,{{0,0,0,0}});
  std::vector<Colour> seedPixels(64*64,Colour{0,0,0,0});
  for(unsigned y=0;y<26;++y)for(unsigned x=0;x<64;++x)seedPixels[y*64+x]={.3f,.008f,.01f,1};
  auto seeds=texture(64,64,seedPixels);Texture bloodBase=seeds;
  auto rivulet=texture(1,1,{{.75f,.5f,.5f,0}});
  auto dry=texture(1,1,{{128.f/255,128.f/255,.5f,.5f}});
  Texture bloodWet=texture(1,1,{{1,1,1,1}});auto noWet=texture(1,1,{{0,0,0,1}});
  const ovl::BloodImpact* impact=nullptr;
  ComPtr<ID3D11BlendState> bloodBlend;D3D11_BLEND_DESC blendDesc{};auto& rtBlend=blendDesc.RenderTarget[0];
  rtBlend.BlendEnable=TRUE;rtBlend.SrcBlend=rtBlend.SrcBlendAlpha=D3D11_BLEND_ONE;
  rtBlend.DestBlend=rtBlend.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
  rtBlend.BlendOp=rtBlend.BlendOpAlpha=D3D11_BLEND_OP_ADD;rtBlend.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
  HR(device->CreateBlendState(&blendDesc,&bloodBlend),"impact premultiplied blend");
  context->OMSetRenderTargets(0,nullptr,nullptr);targetView.Reset();target.Reset();
  targetDesc.Width=targetDesc.Height=64;
  HR(device->CreateTexture2D(&targetDesc,nullptr,&target),"blood output");
  HR(device->CreateRenderTargetView(target.Get(),nullptr,&targetView),"blood RTV");
  unsigned bloodWidth=64,bloodHeight=64;
  const auto drawBlood=[&](Texture& path,float seconds,float level=1.f,bool encoded=false,bool enabled=true,bool append=false) {
    q={};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.uvScale[0]=q.uvScale[1]=1;q.transform[1]=float(bloodWidth)/bloodHeight;
    q.tint[0]=q.tint[1]=q.tint[2]=1;q.tint[3]=level*blood.blood.maxOpacity;
    q.params[0]=encoded?0.f:1.f;q.timing[0]=seconds;
    if(enabled)ovl::ConfigureBloodFlow(blood,q.tint[3],true,q,true);
    else {q.wet[0]=100;q.wet[1]=1;q.wet[2]=1;q.wet[3]=2;}
    if(impact){q.tint[3]*=.5f;auto mark=*impact;mark.age=seconds;mark.Apply(q);}
    nv={};context->UpdateSubresource(nvCB.Get(),0,nullptr,&nv,0,0);
    context->PSSetConstantBuffers(2,1,nvCB.GetAddressOf());
    context->OMSetRenderTargets(1,targetView.GetAddressOf(),nullptr);const float zero[4]{};if(!append)context->ClearRenderTargetView(targetView.Get(),zero);
    D3D11_VIEWPORT viewport{0,0,float(bloodWidth),float(bloodHeight),0,1};context->RSSetViewports(1,&viewport);
    context->OMSetBlendState(append?bloodBlend.Get():nullptr,nullptr,~0u);context->PSSetShader(ps.Get(),nullptr,0);
    context->UpdateSubresource(quadCB.Get(),0,nullptr,&q,0,0);
    context->PSSetShaderResources(0,1,bloodBase.view.GetAddressOf());context->PSSetShaderResources(3,1,path.view.GetAddressOf());
    context->PSSetShaderResources(1,1,bloodWet.view.GetAddressOf());
    context->Draw(4,0);return read(target.Get());
  };
  const auto red=drawBlood(rivulet,1);const auto pixel=red[32*64+32];
  check(pixel[3]>.79f&&pixel[0]>pixel[1]*20&&pixel[0]>pixel[2]*20,"blood flow is red on an empty pixel downstream from wet artwork, never white/grey");
  const float srgbRed=std::pow((.34f+.055f)/1.055f,2.4f);
  check(std::abs(pixel[0]-srgbRed*.8f)<1e-5f,"blood colour is transfer-converted once then premultiplied once");
  const auto encoded=drawBlood(rivulet,1,1,true);
  check(std::abs(encoded[32*64+32][0]-.34f*.8f)<1e-5f && encoded[32*64+32][0]>encoded[32*64+32][1]*8 && encoded[32*64+32][0]>encoded[32*64+32][2]*8,"encoded target retains authored red without double tint");
  const auto none=drawBlood(rivulet,1,0);bool clean=true;for(const auto& p:none)for(float c:p)clean &= c==0;
  check(clean,"zero engine blood level leaves no runnels or residual coverage");
  blood.blood.flowSpeed=0;const auto staticSplash=drawBlood(rivulet,1);blood.blood.flowSpeed=1;
  const auto neutral=drawBlood(dry,1);
  check(neutral==staticSplash,"neutral RG normals add no blood to the static splash from BA controls");
  bloodBase=emptyBlood;auto savedWet=bloodWet;bloodWet=noWet;
  const auto unsupported=drawBlood(rivulet,1);clean=true;for(const auto& p:unsupported)for(float c:p)clean &= c==0;
  check(clean,"dry authored wet mask prevents free-floating runnels");bloodWet=savedWet;
  const auto ordinary=drawBlood(rivulet,1,1,false,false);clean=true;for(const auto& p:ordinary)for(float c:p)clean &= c==0;
  check(clean,"rain clocks and positive material flags never activate blood on other artwork");
  bloodBase=seeds;
  // Zero BA Y-flow isolates the shared rain scroller's downward drift.
  std::vector<Colour> stripes(64,Colour{128.f/255,128.f/255,.5f,0});
  // A narrow feature over half a second stays wholly inside the wet-support
  // fan, so its centroid measures advection rather than boundary clipping.
  stripes[9]={.75f,.5f,.5f,0};
  auto stripe=texture(1,64,stripes);const auto before=drawBlood(stripe,0),after=drawBlood(stripe,.5f);
  const auto centre=[&](const std::vector<Colour>& data) {double mass=0,moment=0;for(unsigned y=0;y<64;++y)for(unsigned x=0;x<64;++x){const float moving=std::max(0.f,data[y*64+x][3]-staticSplash[y*64+x][3]);mass+=moving;moment+=y*moving;}return mass>0?moment/mass:-1;};
  std::cout<<"BLOOD moving-only centroid: "<<centre(before)<<" -> "<<centre(after)<<"\n";
  check(centre(before)>0&&centre(after)>centre(before)+4&&centre(after)<centre(before)+7,"shared rain path advects blood downward at the expected rate within wet support");
  blood.blood.flowSpeed=0;const auto frozen=drawBlood(rivulet,5);
  check(frozen==staticSplash,"zero flow speed leaves the static artwork path untouched");blood.blood.flowSpeed=1;
  if(!authoredRoot.empty()) {
    ComPtr<ID3D11Resource> resource;Texture authored;
    HR(DirectX::CreateDDSTextureFromFile(device.Get(),(authoredRoot/"glass-fx/rivulets.dds").c_str(),&resource,&authored.view),"original rain flow data");
    HR(resource.As(&authored.texture),"original rain resource");
    const auto a=drawBlood(authored,1),b=drawBlood(authored,4);unsigned covered=0,changed=0;bool hue=true;
    for(size_t n=0;n<a.size();++n){if(a[n][3]>.001f){++covered;hue &= a[n][0]>a[n][1]*20&&a[n][0]>a[n][2]*20;}if(std::abs(a[n][3]-b[n][3])>.001f)++changed;}
    check(covered>0&&changed>0&&hue,"actual shipped rain map produces changing red blood paths");
    std::cout<<"BLOOD original rain map: covered="<<covered<<" changed="<<changed<<" /4096\n";
    // Consumer art pass: original native-derived splash + actual shared rain
    // map. Export only in this test, never in the runtime DLL.
    Texture artwork;resource.Reset();
    HR(DirectX::CreateDDSTextureFromFile(device.Get(),(authoredRoot/"ranger-interior/visor-blood-stamps.dds").c_str(),&resource,&artwork.view),"native-derived splash art");
    HR(resource.As(&artwork.texture),"splash art texture");bloodBase=artwork;
    resource.Reset();Texture wetArt;
    HR(DirectX::CreateDDSTextureFromFile(device.Get(),(authoredRoot/"ranger-interior/visor-blood-stamps-wet.dds").c_str(),&resource,&wetArt.view),"authored wet mask");
    HR(resource.As(&wetArt.texture),"wet mask texture");bloodWet=wetArt;
    blood.blood.maxOpacity=.7f;blood.blood.color={.3f,.008f,.01f};
    bloodWidth=512;bloodHeight=288;
    context->OMSetRenderTargets(0,nullptr,nullptr);targetView.Reset();target.Reset();targetDesc.Width=bloodWidth;targetDesc.Height=bloodHeight;
    HR(device->CreateTexture2D(&targetDesc,nullptr,&target),"blood art output");
    HR(device->CreateRenderTargetView(target.Get(),nullptr,&targetView),"blood art RTV");
    ovl::BloodImpact selected{1,0,ovl::BloodHashSeed(123),true};impact=&selected;
    blood.blood.flowSpeed=0;const auto still=drawBlood(authored,0);blood.blood.flowSpeed=.45f;
    const auto fresh=drawBlood(authored,0),settling=drawBlood(authored,8,1-8.f/30),drying=drawBlood(authored,18,1-18.f/30);
    unsigned added=0,visibleFlow=0,centreWet=0,staticCovered=0;float maxExtra=0;for(unsigned y=0;y<bloodHeight;++y)for(unsigned x=0;x<bloodWidth;++x) {
      const auto n=y*bloodWidth+x;
      if(still[n][3]>.001f)++staticCovered;
      const float extra=fresh[n][3]-still[n][3];maxExtra=std::max(maxExtra,extra);
      if(extra>1e-4f)++added;if(extra>.02f)++visibleFlow;
      if(x>bloodWidth*.30f&&x<bloodWidth*.75f&&y>bloodHeight*.2f&&y<bloodHeight*.75f)
        for(const auto* phase:{&fresh,&settling,&drying})if((*phase)[n][3]>0)++centreWet;
    }
    std::cout<<"BLOOD impact flow: added="<<added<<" visible="<<visibleFlow<<" maxExtra="<<maxExtra<<" static="<<staticCovered<<"\n";
    check(added>=20,"small per-hit stamp retains additional moving coverage");
    check(visibleFlow>=10,"per-hit runnels have visible extra opacity inside bounded mark geometry");
    check(centreWet==0,"art pass leaves the central aiming area free of extra blood");
    const auto cleanArt=drawBlood(authored,20,0);bool cleared=true;for(const auto& p:cleanArt)for(float c:p)cleared &= c==0;
    check(cleared,"consumer art and runnels both clear at zero engine level");
    std::vector<std::vector<Colour>> variants;
    for(unsigned token:{123u,456u,789u,1024u}) {
      ovl::BloodImpact variant{token,2,ovl::BloodHashSeed(token),true};impact=&variant;
      const auto image=drawBlood(authored,2);variants.push_back(image);
      unsigned central=0;for(unsigned y=58;y<216;++y)for(unsigned x=180;x<333;++x)if(image[y*bloodWidth+x][3]>0)++central;
      check(central==0,"per-hit geometry preserves the central aiming area");
    }
    check(variants[0]!=variants[1]&&variants[1]!=variants[2],"different impacts render different native shapes and placements");
    impact=&selected;const auto stable=drawBlood(authored,2);
    check(stable==drawBlood(authored,2),"one hit never jitters with repeated rendering");
    ovl::BloodImpact second{2,0,ovl::BloodHashSeed(456),true};impact=&second;
    const auto combined=drawBlood(authored,0,1,false,true,true);
    float peak=0;for(const auto& pixel:combined)peak=std::max(peak,pixel[3]);
    check(peak<=.57751f,"two premultiplied marks remain below the approved 0.7 opacity budget even when overlapping");
    impact=nullptr;
    std::ofstream preview("build/shader-check/blood-taste.ppm",std::ios::binary);
    preview<<"P6\n"<<bloodWidth*3<<" "<<bloodHeight<<"\n255\n";
    const auto encode=[](float v){return v<=.0031308f?12.92f*v:1.055f*std::pow(v,1/2.4f)-.055f;};
    const std::vector<Colour>* frames[]{&fresh,&settling,&drying};
    for(unsigned y=0;y<bloodHeight;++y)for(const auto* frame:frames)for(unsigned x=0;x<bloodWidth;++x)for(unsigned c=0;c<3;++c) {
      const auto& p=(*frame)[y*bloodWidth+x];const auto value=static_cast<unsigned char>(std::clamp(encode(p[c]+.11f*(1-p[3])),0.f,1.f)*255+.5f);preview.write(reinterpret_cast<const char*>(&value),1);
    }
    std::ofstream placements("build/shader-check/blood-impacts.ppm",std::ios::binary);
    placements<<"P6\n"<<bloodWidth*5<<" "<<bloodHeight<<"\n255\n";
    for(unsigned y=0;y<bloodHeight;++y)for(unsigned frame=0;frame<5;++frame)for(unsigned x=0;x<bloodWidth;++x)for(unsigned c=0;c<3;++c) {
      const auto& p=(frame<4?variants[frame]:combined)[y*bloodWidth+x];
      const auto value=static_cast<unsigned char>(std::clamp(encode(p[c]+.11f*(1-p[3])),0.f,1.f)*255+.5f);placements.write(reinterpret_cast<const char*>(&value),1);
    }
    std::cout<<"BLOOD art candidate: added="<<added<<" visible="<<visibleFlow<<" maxExtra="<<maxExtra<<" central="<<centreWet<<"; neutral-background preview build/shader-check/blood-taste.ppm\n";
  }
  q=savedQ;nv=savedNV;
}

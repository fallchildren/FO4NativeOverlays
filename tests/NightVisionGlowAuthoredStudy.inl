// Optional consumer-asset diagnostic. Included inside CheckNightVisionGlow so
// the same production shaders/field and test draw helpers are used. The scene
// remains synthetic; neither these measurements nor success validate live NV.
const auto dds=[&](const char* name) {
  Texture image;ComPtr<ID3D11Resource> resource;
  const auto path=std::filesystem::absolute(authoredRoot/name);
  HR(DirectX::CreateDDSTextureFromFile(device.Get(),path.c_str(),&resource,&image.view),"authored DDS");
  HR(resource.As(&image.texture),"authored DDS texture");return image;
};
auto lens=dds("glass-fx/lens-mask.dds"),bottom=dds("ranger-interior/interior-albedo.dds"),top=dds("ranger-interior/brow-albedo.dds");
sourceAperture=lens;structuralMasks={&bottom,&top};
q.rect[0]=q.rect[1]=-1.13f;q.rect[2]=q.rect[3]=2.26f;q.transform[1]=16.f/9;
glow={};glow.frame[0]=1.f/128;glow.frame[1]=1.f/64;
source(true); // REQUIRED: this actually draws both authored structural masks.
regions=read(field.texture.Get(),6);
check(regions[0][1]>0&&regions[1][1]>0,"authored masked field contains synthetic NV energy");
std::cout<<"AUTHORED synthetic source after BOTH masks: green="<<regions[0][1]<<","<<regions[1][1]<<"\n";
outputWidth=512;outputHeight=288;targetDesc.Width=outputWidth;targetDesc.Height=outputHeight;
HR(device->CreateTexture2D(&targetDesc,nullptr,target.ReleaseAndGetAddressOf()),"authored output");
HR(device->CreateRenderTargetView(target.Get(),nullptr,targetView.ReleaseAndGetAddressOf()),"authored RTV");
glow.control[0]=1;glow.control[1]=1.1f;glow.control[2]=.5f;glow.control[3]=.02f;
for(unsigned j=0;j<2;++j) {
  glow.emitters[j][0]=.5f+.5f*(q.rect[0]+(.35f+.30f*j)*q.rect[2]);
  glow.emitters[j][1]=.5f;glow.emitters[j][2]=.12f;
}
glow.frame[2]=16.f/9;glow.frame[3]=1;
const auto measure=[&](const char* label,Texture& base,Texture& normals) {
  glow.control[1]=0;const auto off=render(base,normals);
  glow.control[1]=1.1f;const auto on=render(base,normals);
  env.ambientGain[2]=8;const auto unshadowed=render(base,normals);env.ambientGain[2]=0;
  double sum=0,open=0,peak=0;unsigned covered=0,affected=0;
  for(size_t p=0;p<on.size();++p)if(on[p][3]>.01f) {
    ++covered;const double delta=on[p][1]-off[p][1];sum+=delta;
    open+=unshadowed[p][1]-off[p][1];peak=std::max(peak,delta);if(delta>1e-6)++affected;
  }
  check(covered>0&&affected>0&&std::isfinite(sum),"authored material receives finite synthetic light");
  std::cout<<"AUTHORED direct-only receiver="<<label<<" covered="<<covered<<" changed="<<affected
    <<" meanLinearGreen="<<sum/std::max(covered,1u)<<" maxLinearGreen="<<peak
    <<" meanUnshadowed="<<open/std::max(covered,1u)<<"\n";
};
auto bottomNormal=dds("ranger-interior/mask-normal.dds"),topNormal=dds("ranger-interior/helmet-normal.dds");
material=dds("ranger-interior/mask-material-height-v1.dds");
q.params[3]=11;q.keyDirection[3]=.34488007f;q.fillDirection[3]=.19399504f;q.keyColor[3]=.06f;q.fillColor[3]=.032f;
env.ambientGain[1]=7;measure("mask",bottom,bottomNormal);
material=dds("ranger-interior/helmet-material-height-v1.dds");q.keyDirection[3]=.34707168f;q.fillDirection[3]=.19522780f;
measure("helmet",top,topNormal);

// Calibrate the synthetic scene so the field matches energy measured live with
// the glass self-masking fix (left green ~.214, right ~.103, aperture alpha ~.87).
// This is the regression that the intended illumination is actually visible at
// realistic field energy, not merely nonzero with a full-scale synthetic field.
{
  const auto buildScene=[&](float radiance) {
    std::vector<Colour> pixels(128*64);
    for(unsigned y=0;y<64;++y)for(unsigned x=0;x<128;++x) {
      const float v=x<64?radiance:radiance*.5f;pixels[y*128+x]={v,v,v,1};
    }
    return texture(128,64,pixels);
  };
  const auto savedScene=scene;
  float radiance=.6f;
  for(unsigned pass=0;pass<4;++pass) {
    scene=buildScene(radiance);source(false);regions=read(field.texture.Get(),6);
    const float measured=regions[0][1];
    if(std::abs(measured-.214f)<=.02f)break;
    radiance=std::max(radiance*.214f/std::max(measured,1e-4f),1e-4f);
  }
  std::cout<<"AUTHORED calibrated field: green="<<regions[0][1]<<","<<regions[1][1]
    <<" alpha="<<regions[0][3]<<","<<regions[1][3]<<" sceneRadiance="<<radiance<<"\n";
  check(std::abs(regions[0][1]-.214f)<.03f,"synthetic scene reproduces measured live field energy");
  check(regions[0][3]>.5f,"field aperture coverage reproduces the live unmasked value");
  material=dds("ranger-interior/mask-material-height-v1.dds");
  q.keyDirection[3]=.34488007f;q.fillDirection[3]=.19399504f;
  glow.control[1]=0;const auto baseline=render(bottom,bottomNormal);
  glow.control[1]=1.1f;const auto illuminated=render(bottom,bottomNormal);
  double sum=0,peak=0;unsigned covered=0;
  for(size_t p=0;p<illuminated.size();++p)if(illuminated[p][3]>.01f) {
    ++covered;const double delta=illuminated[p][1]-baseline[p][1];sum+=delta;peak=std::max(peak,delta);
  }
  const double mean=sum/std::max(covered,1u);
  std::cout<<"AUTHORED production-magnitude illumination: mean="<<mean<<" max="<<peak
    <<" covered="<<covered<<"\n";
  check(mean>.002,"realistic field energy produces visible interior illumination");
  check(peak<.4,"illumination stays below an obviously blown-out level");
  scene=savedScene;
}

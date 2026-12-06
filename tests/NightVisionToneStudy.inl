// Included inside the GPU fixture: static transfer-function evidence, not proof
// of an engine exposure match or user approval of the screenshot appearance.
{
  const auto savedQuad=q;const auto savedNV=nv;const auto savedScene=scene;
  ovl::PipelineState caller(context.Get());
  D3D11_TEXTURE2D_DESC desc{};desc.Width=32;desc.Height=16;desc.MipLevels=desc.ArraySize=1;
  desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
  ComPtr<ID3D11Texture2D> output;ComPtr<ID3D11RenderTargetView> view;
  HR(device->CreateTexture2D(&desc,nullptr,&output),"NV tone target");
  HR(device->CreateRenderTargetView(output.Get(),nullptr,&view),"NV tone RTV");
  const auto encode=[](float x){return x<=.0031308f?x*12.92f:1.055f*std::pow(x,1.f/2.4f)-.055f;};
  const auto decode=[](float x){return x<=.04045f?x/12.92f:std::pow((x+.055f)/1.055f,2.4f);};
  std::vector<Colour> gradient(32*16);
  for(unsigned y=0;y<16;++y)for(unsigned x=0;x<32;++x){float g=std::pow(x/31.f,4)*2;gradient[y*32+x]={g,g,g,1};}
  scene=texture(32,16,gradient);
  q={};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.uvScale[0]=q.uvScale[1]=1;q.transform[1]=2;
  q.tint[0]=q.tint[1]=q.tint[2]=q.tint[3]=1;
  nv={};nv.tint[0]=.3647f;nv.tint[1]=.7647f;nv.tint[2]=.2980f;nv.tint[3]=1;
  nv.grading[0]=2;nv.grading[1]=1.2f;nv.control[0]=nv.control[1]=1;
  const auto world=[&](bool reference,bool linear) {
    q.params[0]=linear?1.f:0.f;nv.grading[3]=reference?1.f:0.f;
    context->UpdateSubresource(quadCB.Get(),0,nullptr,&q,0,0);context->UpdateSubresource(nvCB.Get(),0,nullptr,&nv,0,0);
    context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);
    context->VSSetConstantBuffers(0,1,quadCB.GetAddressOf());context->PSSetConstantBuffers(0,1,quadCB.GetAddressOf());context->PSSetConstantBuffers(2,1,nvCB.GetAddressOf());
    context->PSSetShaderResources(3,1,scene.view.GetAddressOf());context->OMSetRenderTargets(1,view.GetAddressOf(),nullptr);context->OMSetBlendState(nullptr,nullptr,~0u);
    D3D11_VIEWPORT viewport{0,0,32,16,0,1};context->RSSetViewports(1,&viewport);context->Draw(4,0);return read(output.Get());
  };
  const auto legacy=world(false,true),reference=world(true,true);
  float legacyError{},shadowLegacy{},shadowReference{};unsigned clippedLegacy{},clippedReference{},detailLegacy{},detailReference{};
  bool finite=true,monotonic=true;
  for(unsigned x=0;x<32;++x){
    const float g=gradient[x][0];float display=encode(g*1.25f/(1.f+g*.25f));
    display=std::pow(std::max(display,0.f),1.f/1.10f);display=(display*2-.5f)*1.2f+.5f;
    for(unsigned c=0;c<3;++c){float expected=decode(std::clamp(display*nv.tint[c],0.f,1.f));legacyError=std::max(legacyError,std::abs(legacy[x][c]-expected));
      finite &= std::isfinite(reference[x][c])&&reference[x][c]>=0&&reference[x][c]<=1;
      if(x)monotonic &= reference[x][c]+1e-6f>=reference[x-1][c];}
    if(g<.05f){shadowLegacy+=legacy[x][1];shadowReference+=reference[x][1];detailLegacy+=legacy[x][1]>0;detailReference+=reference[x][1]>0;}
    clippedLegacy+=legacy[x][1]>=.9999f;clippedReference+=reference[x][1]>=.9999f;
    finite &= reference[x][3]==1;
  }
  check(legacyError<2e-5f,"legacy world profile matches its independent original transfer function");
  check(finite&&monotonic,"reference world tone is finite, monotonic and alpha preserving");
  check(reference[0][0]==0&&reference[0][1]==0&&reference[0][2]==0,"reference does not add a grey pedestal to black");
  check(detailReference>detailLegacy,"reference retains more nonzero shadow samples without requiring brighter aggregate energy");
  check(clippedReference<clippedLegacy,"reference shoulder reduces highlight clipping");
  const auto mid=12;
  {
    // Mid/high values retain the pre-toe transfer, followed by the new explicit
    // static luminance calibration. This must not be mistaken for adaptation.
    const unsigned stable=22; // gradient sample whose display value is far above .35
    const auto previousCurve=[&](float g)->std::array<float,4>{
      float light=1.25f*g/(1.f+g*.25f);
      float display=std::pow(std::max(1.055f*std::pow(std::max(light,0.f),1.f/2.4f)-.055f,0.f),1.f/1.10f);
      display=std::max(display*2.f,0.f); // evaluated brightness
      display=(display-.5f)*1.08f+.5f;   // softened contrast, no toe above pivot
      float peak=std::max(display,0.f);
      if(peak>.8f){float excess=peak-.8f;display*=(.8f+excess/(1.f+excess/.2f))/peak;}
      return {display*nv.tint[0],display*nv.tint[1],display*nv.tint[2],display};
    };
    const auto expected=previousCurve(gradient[stable][0]);
    const float linear=decode(std::clamp(expected[3],0.f,1.f));
    Colour unbalanced{};for(unsigned c=0;c<3;++c)unbalanced[c]=encode(linear*nv.tint[c]);
    float y=.2126f*unbalanced[0]+.7152f*unbalanced[1]+.0722f*unbalanced[2];
    float scale=std::pow(std::max(std::clamp(y,0.f,1.f),1e-6f),.35f);
    for(unsigned c=0;c<3;++c)
      check(std::abs(reference[stable][c]-decode(unbalanced[c]*scale))<3e-6f,"reference calibration matches the independent luminance transfer");
    check(reference[stable][1]<linear*nv.tint[1],"calibration reduces lifted middle/high values rather than adding brightness");
    check(std::abs(encode(reference[stable][0])/encode(reference[stable][1])-unbalanced[0]/unbalanced[1])<2e-5f &&
      std::abs(encode(reference[stable][2])/encode(reference[stable][1])-unbalanced[2]/unbalanced[1])<2e-5f,"static balance preserves evaluated display tint ratios");
    // A dim value that the linear step erased must now be recoverable, and the
    // quantity must still preserve exact black (checked above) and remain
    // strictly below the midtone (monotonic check above).
    unsigned dim{};float dimValue=1.f;
    for(unsigned x=1;x<32;++x){if(reference[x][1]>0&&reference[x][1]<dimValue){dimValue=reference[x][1];dim=x;}}
    check(dim>0&&dimValue>0,"dim shadow samples stay above black after the toe");
    check(reference[dim][1]<reference[stable][1],"recovered shadow detail stays below midtone");
  }
  check(reference[mid][0]/reference[mid][1]>legacy[mid][0]/legacy[mid][1] &&
    reference[mid][2]/reference[mid][1]>legacy[mid][2]/legacy[mid][1],"reference tint is less green-dominant in midtones");
  q.params[0]=1;nv.grading[3]=0;source(false);const auto sourceLegacy=read(field.texture.Get(),6);
  check(sourceLegacy[0][1]>.001f,"world/source independence check uses nonzero illumination energy");
  nv.grading[3]=1;source(false);check(read(field.texture.Get(),6)==sourceLegacy,"world reference selector does not alter helmet emission source");
  nv.control[3]=1;check(world(false,true)==world(true,true),"raw bootstrap bypasses both tone profiles identically");nv.control[3]=0;
  nv.tint[3]=0;nv.grading[0]=nv.grading[1]=nv.grading[2]=1;
  check(world(false,true)==world(true,true),"neutral activation preserves original world output");
  nv.control[0]=0;check(world(false,true)==world(true,true),"NV off is identical across profiles");nv.control[0]=1;
  nv.tint[3]=1;nv.grading[0]=2;nv.grading[1]=1.2f;nv.grading[2]=0;
  auto encodedGradient=gradient;for(auto& p:encodedGradient)for(unsigned c=0;c<3;++c)p[c]=encode(p[c]);scene=texture(32,16,encodedGradient);
  const auto encoded=world(true,false);float gammaError{};
  for(unsigned n=0;n<encoded.size();++n)for(unsigned c=0;c<3;++c)gammaError=std::max(gammaError,std::abs(decode(encoded[n][c])-reference[n][c]));
  check(gammaError<3e-5f,"reference encoded and linear target paths agree");
  std::cout<<"NV reference tone: legacyError="<<legacyError<<" shadowGreen="<<shadowLegacy<<"->"<<shadowReference<<" clippedGreen="<<clippedLegacy<<"->"<<clippedReference<<" gammaError="<<gammaError<<"\n";
  q=savedQuad;nv=savedNV;scene=savedScene;caller.Restore();
}

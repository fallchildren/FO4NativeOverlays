#pragma once
#include "../native/src/SceneStudy.h"
#include <fstream>
namespace ovl {
struct SceneStudyTestAccess {
    static void Arm(SceneStudy& study,const std::filesystem::path& root,bool order=false,bool marker=false) {
        study.root_=root;study.armedFrame_=true;study.order_=order;study.inner_=study.markerTrial_=marker;study.deadline_=GetTickCount64()+10000;
    }
};
}
static void CheckSceneStudy(ID3D11Device* device,ID3D11DeviceContext* context,
    ID3D11Texture2D* scene,ID3D11RenderTargetView* target,const void* constants,unsigned size,
    const std::array<float,4>& expected) {
    const auto root=std::filesystem::temp_directory_path()/("native-overlays-study-test-"+std::to_string(GetTickCount64()));
    ovl::SceneStudy study;ovl::SceneStudyTestAccess::Arm(study,root);
    if(!study.Begin(device,context,scene,DXGI_FORMAT_R32G32B32A32_FLOAT,true))throw std::runtime_error("study begin failed");
    context->OMSetRenderTargets(1,&target,nullptr);
    D3D11_BLEND_DESC blend{};blend.RenderTarget[0].BlendEnable=TRUE;blend.RenderTarget[0].SrcBlend=D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlend=D3D11_BLEND_INV_SRC_ALPHA;blend.RenderTarget[0].BlendOp=D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ONE;blend.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_ZERO;
    blend.RenderTarget[0].BlendOpAlpha=D3D11_BLEND_OP_ADD;blend.RenderTarget[0].RenderTargetWriteMask=15;
    Microsoft::WRL::ComPtr<ID3D11BlendState> original;HR(device->CreateBlendState(&blend,&original),"study blend");
    const float factors[]{.1f,.2f,.3f,.4f};context->OMSetBlendState(original.Get(),factors,0xfffffff1);
    study.Layer(device,context,"test:1","pigment\nquoted\".dds",constants,size);
    study.Layer(device,context,"test:1","second.dds",constants,size);
    study.Layer(device,context,"test:1","third.dds",constants,size);study.End();
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> restored;context->OMGetRenderTargets(1,&restored,nullptr);
    Microsoft::WRL::ComPtr<ID3D11BlendState> restoredBlend;float got[4]{};UINT mask{};context->OMGetBlendState(&restoredBlend,got,&mask);
    if(restored.Get()!=target||restoredBlend!=original||mask!=0xfffffff1||!std::equal(std::begin(got),std::end(got),std::begin(factors)))throw std::runtime_error("study changed OM state");
    Microsoft::WRL::ComPtr<ID3D11Resource> targetResource;target->GetResource(&targetResource);
    Microsoft::WRL::ComPtr<ID3D11Texture2D> originalTexture;HR(targetResource.As(&originalTexture),"study original texture");
    D3D11_TEXTURE2D_DESC desc{};originalTexture->GetDesc(&desc);desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> verify;HR(device->CreateTexture2D(&desc,nullptr,&verify),"study original staging");context->CopyResource(verify.Get(),originalTexture.Get());
    D3D11_MAPPED_SUBRESOURCE read{};HR(context->Map(verify.Get(),0,D3D11_MAP_READ,0,&read),"study original read");
    const auto* originalPixel=reinterpret_cast<const float*>(static_cast<const unsigned char*>(read.pData)+8*read.RowPitch)+8*4;
    bool unchanged=true;for(int c=0;c<4;++c)unchanged&=std::abs(originalPixel[c]-expected[c])<1e-5f;context->Unmap(verify.Get(),0);
    if(!unchanged)throw std::runtime_error("study modified original render target pixels");
    context->Flush();std::filesystem::path folder;
    for(int n=0;n<1000;++n) {
        study.Poll(context,false);
        for(const auto& entry:std::filesystem::directory_iterator(root))folder=entry.path();
        if(std::filesystem::exists(folder/"complete.txt"))break;
        Sleep(1);
    }
    if(!std::filesystem::exists(folder/"complete.txt"))throw std::runtime_error("study readback not completed");
    std::ifstream file(folder/"layer-0.dds",std::ios::binary);std::array<unsigned,37> header{};file.read(reinterpret_cast<char*>(header.data()),sizeof(header));
    if(header[0]!=0x20534444||header[32]!=2||header[4]!=16||header[3]!=16)throw std::runtime_error("study DDS header invalid");
    file.seekg(148+(8*16+8)*16);std::array<float,4> pixel{};file.read(reinterpret_cast<char*>(pixel.data()),sizeof(pixel));
    for(int c=0;c<4;++c)if(std::abs(pixel[c]-expected[c])>1e-5f)throw std::runtime_error("study shader plane differs from actual output");
    if(!std::filesystem::exists(folder/"layer-1.dds")||std::filesystem::exists(folder/"layer-2.dds"))throw std::runtime_error("study layer limit bypassed");
    if(std::filesystem::file_size(folder/"layer-0.constants")!=size)throw std::runtime_error("study constant capture size mismatch");
    ovl::SceneStudyPolicy policy;
    if(policy.Trigger(false,true,true,false,0)||policy.Trigger(true,true,true,false,1))throw std::runtime_error("study disabled/held trigger");
    for(unsigned n=0;n<4;++n) {
        const auto now=3000ull*(n+1);
        policy.Trigger(true,true,false,false,now);
        if(!policy.Trigger(true,true,true,false,now))throw std::runtime_error("study valid edge lost");
        policy.Trigger(true,true,false,false,now+100);
        if(policy.Trigger(true,true,true,false,now+200))throw std::runtime_error("study repeated within cooldown");
    }
    policy.Trigger(true,true,false,false,16000);if(policy.Trigger(true,true,true,false,16001))throw std::runtime_error("study process cap bypassed");
    file.close();std::filesystem::remove_all(root);context->OMSetBlendState(nullptr,nullptr,0xffffffff);context->OMSetRenderTargets(0,nullptr,nullptr);
    ovl::SceneStudyTestAccess::Arm(study,root,true);
    const std::array<const char*,4> names{"ui-entry-scene","ui-exit-scene","ui-exit-output","present-output"};
    for(unsigned n=0;n<names.size();++n) {
        const float color[]{float(n)*.25f,0,0,1};context->ClearRenderTargetView(target,color);
        study.OrderStage(context,target,n,16,16);if(n==0)study.End();
    }
    context->Flush();folder.clear();
    for(int n=0;n<1000;++n) {
        study.Poll(context,false);
        for(const auto& entry:std::filesystem::directory_iterator(root))folder=entry.path();
        if(std::filesystem::exists(folder/"complete.txt"))break;
        Sleep(1);
    }
    if(!std::filesystem::exists(folder/"complete.txt"))throw std::runtime_error("frame-order readback not completed");
    for(unsigned n=0;n<names.size();++n) {
        std::ifstream checkpoint(folder/(std::string(names[n])+".dds"),std::ios::binary);
        checkpoint.seekg(148);float red=-1;checkpoint.read(reinterpret_cast<char*>(&red),sizeof(red));
        if(red!=float(n)*.25f)throw std::runtime_error("checkpoint did not preserve the stage's pixels");
    }
    std::filesystem::remove_all(root);
    std::cout<<"PASS frame-order study: four independent checkpoints in submission order\n";
    ovl::SceneStudyTestAccess::Arm(study,root,true,true);
    desc.Width=256;desc.Height=144;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags=D3D11_BIND_RENDER_TARGET;desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> markerTarget;HR(device->CreateTexture2D(&desc,nullptr,&markerTarget),"marker texture");
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> markerView;HR(device->CreateRenderTargetView(markerTarget.Get(),nullptr,&markerView),"marker view");
    const float black[4]{};context->ClearRenderTargetView(markerView.Get(),black);
    study.OrderStage(context,markerView.Get(),0,256,144);
    study.OrderStage(context,markerView.Get(),1,0,0,1);
    if(study.PaintInnerMarker(context,markerView.Get(),2)||!study.PaintInnerMarker(context,markerView.Get(),1)||study.PaintInnerMarker(context,markerView.Get(),1))
        throw std::runtime_error("unexpected marker branch/one-shot behavior");
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> markerRead;HR(device->CreateTexture2D(&desc,nullptr,&markerRead),"marker staging");
    context->CopyResource(markerRead.Get(),markerTarget.Get());
    HR(context->Map(markerRead.Get(),0,D3D11_MAP_READ,0,&read),"marker read");
    const auto at=[&](unsigned x,unsigned y){return reinterpret_cast<const unsigned*>(static_cast<const unsigned char*>(read.pData)+y*read.RowPitch)[x];};
    const bool confined=(at(139,80)&0xffffff)==0x595959 && (at(25,132)&0xffffff)==0x595959 && at(0,0)==0 && at(140,90)==0;
    context->Unmap(markerRead.Get(),0);study.Reset();std::filesystem::remove_all(root);
    if(!confined)throw std::runtime_error("marker escaped its two rectangles");
    std::cout<<"PASS inner marker: two confined subrects, validated branch and one shot\n";
}

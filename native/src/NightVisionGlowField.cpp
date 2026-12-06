#include "NightVisionGlowField.h"
#include <cmath>
#include <limits>
namespace ovl {
namespace {
float DecodeHalf(std::uint16_t h) noexcept {
    const unsigned e=(h>>10)&31,m=h&1023;
    const float v=e==31 ? (m?std::numeric_limits<float>::quiet_NaN():std::numeric_limits<float>::infinity()) :
        e==0 ? std::ldexp(float(m),-24) : std::ldexp(float(1024+m),int(e)-25);
    return h&0x8000 ? -v : v;
}
}
void NightVisionGlowField::ReleaseSample() noexcept {
    if(_sample){_sample.Reset();bytes-=16;}
    _samplePending=false;sampleStatus="not-requested";
}
bool NightVisionGlowField::QueueSample(ID3D11Device* device,ID3D11DeviceContext* context,
    std::size_t budget,std::uint64_t revision,double now) noexcept {
    if(!valid || !texture || !device || !context || !revision || _samplePending || revision==_sampleRevision)return false;
    _sampleRevision=revision;
    if(!_sample) {
        if(budget<16){sampleStatus="budget";return false;}
        D3D11_TEXTURE2D_DESC d{};d.Width=2;d.Height=d.MipLevels=d.ArraySize=1;
        d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;d.SampleDesc.Count=1;
        d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&_sample))){sampleStatus="create";return false;}
        bytes+=16;
    }
    context->CopySubresourceRegion(_sample.Get(),0,0,0,0,texture.Get(),regionalMip,nullptr);
    _sampleStarted=now;_samplePending=true;sampleStatus="pending";return true;
}
NightVisionGlowField::SamplePoll NightVisionGlowField::PollSample(ID3D11DeviceContext* context,
    double now,Sample& out) noexcept {
    if(!_samplePending)return SamplePoll::Idle;
    if(!context || now-_sampleStarted>2){_samplePending=false;sampleStatus="timeout-or-context";return SamplePoll::Failed;}
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const auto hr=context->Map(_sample.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
    if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return SamplePoll::Pending;
    _samplePending=false;
    if(FAILED(hr)){sampleStatus="map";return SamplePoll::Failed;}
    out.revision=_sampleRevision;
    const auto* half=static_cast<const std::uint16_t*>(mapped.pData);
    for(unsigned r=0;r<2;++r)for(unsigned c=0;c<4;++c)out.regions[r][c]=DecodeHalf(half[r*4+c]);
    context->Unmap(_sample.Get(),0);sampleStatus="ready";return SamplePoll::Ready;
}
void NightVisionGlowField::Reset() noexcept {
    ReleaseSample();_sampleRevision=0;
    target.Reset();view.Reset();texture.Reset();bytes=0;valid=false;
    status="not-requested";_retryAfter=0;
}
bool NightVisionGlowField::Ensure(ID3D11Device* device,std::size_t budget,double now) noexcept {
    valid=false;
    if(texture && view && target) return true;
    if(now<_retryAfter) return false;
    const auto fail=[&](const char* reason) {
        Reset();status=reason;_retryAfter=now+2;return false;
    };
    if(!device || budget<allocationBytes) return fail("budget-or-device");
    constexpr UINT required=D3D11_FORMAT_SUPPORT_SHADER_SAMPLE|D3D11_FORMAT_SUPPORT_RENDER_TARGET|D3D11_FORMAT_SUPPORT_MIP_AUTOGEN;
    UINT supported{};
    if(FAILED(device->CheckFormatSupport(DXGI_FORMAT_R16G16B16A16_FLOAT,&supported)) || (supported&required)!=required)
        return fail("format");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=width;desc.Height=height;desc.MipLevels=0;desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;desc.SampleDesc.Count=1;
    desc.Usage=D3D11_USAGE_DEFAULT;
    desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
    if(FAILED(device->CreateTexture2D(&desc,nullptr,&texture)) ||
        FAILED(device->CreateRenderTargetView(texture.Get(),nullptr,&target)) ||
        FAILED(device->CreateShaderResourceView(texture.Get(),nullptr,&view))) return fail("create");
    bytes=allocationBytes;status="allocated";return true;
}
void NightVisionHaloField::Reset() noexcept {
    target.Reset();view.Reset();texture.Reset();bytes=0;valid=false;
    status="not-requested";_retryAfter=0;
}
bool NightVisionHaloField::Ensure(ID3D11Device* device,std::size_t budget,double now) noexcept {
    valid=false;
    if(texture && view && target)return true;
    if(now<_retryAfter)return false;
    const auto fail=[&](const char* reason){Reset();status=reason;_retryAfter=now+2;return false;};
    if(!device || budget<allocationBytes)return fail("budget-or-device");
    UINT supported{};constexpr UINT required=D3D11_FORMAT_SUPPORT_SHADER_SAMPLE|D3D11_FORMAT_SUPPORT_RENDER_TARGET;
    if(FAILED(device->CheckFormatSupport(DXGI_FORMAT_R16G16B16A16_FLOAT,&supported)) || (supported&required)!=required)return fail("format");
    D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=1;
    d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;d.SampleDesc.Count=1;
    d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    if(FAILED(device->CreateTexture2D(&d,nullptr,&texture)) || FAILED(device->CreateRenderTargetView(texture.Get(),nullptr,&target)) ||
        FAILED(device->CreateShaderResourceView(texture.Get(),nullptr,&view)))return fail("create");
    bytes=allocationBytes;status="allocated";return true;
}
} // namespace ovl

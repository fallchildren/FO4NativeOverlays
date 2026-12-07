#include "MaterialScene.h"
#include <algorithm>
#include <cstdint>

namespace ovl {
void MaterialScene::Reset() noexcept {
    view.Reset();texture.Reset();width=height=0;bytes=0;valid=linear=false;
    _storage=_view=DXGI_FORMAT_UNKNOWN;status="not-captured";
}
bool MaterialScene::Capture(ID3D11Device* device,ID3D11DeviceContext* context,
    ID3D11RenderTargetView* target,std::size_t budget,unsigned activeWidth,unsigned activeHeight) noexcept {
    valid=false;
    const auto fail=[&](const char* why){status=why;return false;};
    if(!device || !context || !target)return fail("no-target");
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;target->GetResource(&resource);
    Microsoft::WRL::ComPtr<ID3D11Texture2D> source;
    if(!resource || FAILED(resource.As(&source)))return fail("not-2d");
    D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);
    D3D11_RENDER_TARGET_VIEW_DESC rtv{};target->GetDesc(&rtv);
    if(desc.ArraySize!=1 || desc.MipLevels!=1 || !desc.Width || !desc.Height ||
        (rtv.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D && rtv.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2DMS))
        return fail("subresources");
    if(!activeWidth && !activeHeight){activeWidth=desc.Width;activeHeight=desc.Height;}
    if(!activeWidth || !activeHeight || activeWidth>desc.Width || activeHeight>desc.Height)
        return fail("invalid-active-extent");
    const bool cropped=activeWidth!=desc.Width || activeHeight!=desc.Height;
    if(cropped && desc.SampleDesc.Count>1)return fail("cropped-msaa-unsupported");
    unsigned bpp=4;
    switch(rtv.Format) {
    case DXGI_FORMAT_R16G16B16A16_FLOAT:bpp=8;break;
    case DXGI_FORMAT_R11G11B10_FLOAT:case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:break;
    default:return fail("format");
    }
    std::uint64_t required=0;
    for(unsigned w=activeWidth,h=activeHeight;;w=std::max(1u,w/2),h=std::max(1u,h/2)) {
        required+=std::uint64_t(w)*h*bpp;if(w==1 && h==1)break;
    }
    if(required>64ull*1024*1024 || required>budget)return fail("budget");
    auto storage=desc.Format,sampleFormat=rtv.Format;
    // Legacy display-encoded UNORM targets need an sRGB view BEFORE mip
    // filtering, not a gamma decode after averaging encoded texels.
    if(rtv.Format==DXGI_FORMAT_R8G8B8A8_UNORM){storage=DXGI_FORMAT_R8G8B8A8_TYPELESS;sampleFormat=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;}
    if(rtv.Format==DXGI_FORMAT_B8G8R8A8_UNORM){storage=DXGI_FORMAT_B8G8R8A8_TYPELESS;sampleFormat=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;}
    UINT support{},resolveSupport{};
    const UINT needed=D3D11_FORMAT_SUPPORT_SHADER_SAMPLE|D3D11_FORMAT_SUPPORT_MIP_AUTOGEN|D3D11_FORMAT_SUPPORT_RENDER_TARGET;
    if(FAILED(device->CheckFormatSupport(sampleFormat,&support)) || (support&needed)!=needed ||
        (desc.SampleDesc.Count>1 && (FAILED(device->CheckFormatSupport(rtv.Format,&resolveSupport)) ||
        !(resolveSupport&D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE))))return fail("filtering-unsupported");
    ID3D11ShaderResourceView* none=nullptr;context->PSSetShaderResources(3,1,&none);
    if(!texture || width!=activeWidth || height!=activeHeight || _storage!=storage || _view!=sampleFormat) {
        Reset();
        auto copy=desc;copy.Width=activeWidth;copy.Height=activeHeight;copy.Format=storage;copy.MipLevels=0;copy.ArraySize=1;copy.SampleDesc={1,0};
        copy.Usage=D3D11_USAGE_DEFAULT;copy.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        copy.CPUAccessFlags=0;copy.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if(FAILED(device->CreateTexture2D(&copy,nullptr,&texture)))return fail("create-texture");
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=sampleFormat;srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels=UINT(-1);
        if(FAILED(device->CreateShaderResourceView(texture.Get(),&srv,&view))) {Reset();return fail("create-view");}
        width=activeWidth;height=activeHeight;bytes=static_cast<std::size_t>(required);
        _storage=storage;_view=sampleFormat;
    }
    context->OMSetRenderTargets(0,nullptr,nullptr);
    if(desc.SampleDesc.Count>1)context->ResolveSubresource(texture.Get(),0,source.Get(),0,rtv.Format);
    else {
        const D3D11_BOX region{0,0,0,activeWidth,activeHeight,1};
        context->CopySubresourceRegion(texture.Get(),0,0,0,0,source.Get(),0,&region);
    }
    context->GenerateMips(view.Get());
    linear=true; // HDR is already linear; encoded UNORM decodes via sRGB SRV.
    valid=true;status="ready";return true;
}
} // namespace ovl

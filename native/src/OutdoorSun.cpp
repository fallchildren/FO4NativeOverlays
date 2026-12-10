#include "OutdoorSun.h"
#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
#include "EngineLighting.h"
#include "OutdoorSunFrame.h"
#include "RE/Fallout.h"
#include "REX/LOG.h"
#include <MinHook.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <intrin.h>
#include <atomic>
#include <cstring>
#include <mutex>

namespace ovl {
namespace {
using Microsoft::WRL::ComPtr;
using DrawPass = void(*)(void*,unsigned,bool);
DrawPass originalDraw{};
std::uintptr_t sunReturns[2]{};
std::atomic<std::uint64_t> session{1};

// Read only at fingerprinted stock call sites or from the validated scene
// capture. A bad engine pointer is an unavailable sample, not a render fault.
bool Read(const void* ptr,std::size_t offset,void* out,std::size_t size) noexcept {
    const auto address=reinterpret_cast<std::uintptr_t>(ptr);
    if(address<0x10000 || offset>UINTPTR_MAX-address || size>UINTPTR_MAX-address-offset)return false;
    __try {std::memcpy(out,reinterpret_cast<const void*>(address+offset),size);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
template<class T> bool ReadAt(const void* ptr,std::size_t offset,T& out) noexcept {
    return Read(ptr,offset,&out,sizeof out);
}
template<std::size_t N> bool Fingerprint(const void* ptr,std::size_t offset,const unsigned char (&bytes)[N]) noexcept {
    unsigned char actual[N];return ReadAt(ptr,offset,actual) && !std::memcmp(actual,bytes,N);
}
struct Anchor {
    OutdoorSunFrame key;
    OutdoorSunProbes probes;
    const void* renderer{};
    unsigned slot{},slice{};
};

bool ReadAnchor(void* pass,ID3D11DeviceContext* context,Anchor& out) noexcept {
    // The .240 branch constructs a one-light pass using the world scene's
    // directional BSLight. Require the exact pass light and stock source.
    __try {
        static REL::Relocation<const std::byte*> state{REL::ID(2712479)};
        static REL::Relocation<std::uintptr_t> sceneVT{REL::ID(646535)}, cameraVT{REL::ID(1305073)},
            directionalVT{RE::VTABLE::BSShadowDirectionalLight[0]}, sunVT{REL::ID(442823)};
        const auto* address=state.get();
        const void* scene{};const void* light{};const void* lights{};const void* listedLight{};
        std::uintptr_t vt{};unsigned char interior{},count{};
        if(!ReadAt(address,0x54,interior) || interior || !ReadAt(address,0x40,out.key.frame) ||
            !ReadAt(address,0,scene) || !ReadAt(scene,0,vt) || vt!=sceneVT.get() ||
            !ReadAt(scene,0x208,light) || !ReadAt(light,0,vt) || vt!=directionalVT.get() ||
            !ReadAt(pass,0x50,count) || count!=1 || !ReadAt(pass,0x30,lights) ||
            !ReadAt(lights,0,listedLight) || listedLight!=light || !ReadAt(light,0xb8,out.key.sun) ||
            !ReadAt(reinterpret_cast<const void*>(out.key.sun),0,vt) || vt!=sunVT.get())return false;
        out.key.scene=reinterpret_cast<std::uintptr_t>(scene);
        const auto* camera=RE::Main::WorldRootCamera();
        const auto basis=ReadLightCameraMemory(Read,camera,cameraVT.get(),0.,true,true);
        if(!basis.valid || !ReadAt(camera,0xa0,out.key.eye) || !FiniteRange(out.key.eye.data(),3,-1e7f,1e7f))return false;
        out.key.camera=reinterpret_cast<std::uintptr_t>(camera);
        std::memcpy(out.key.rows.data(),basis.rows,sizeof basis.rows);
        const void* maps{};unsigned mapCount{},size{},target{};
        float splits[2]{},matrix[4][4]{};
        // Sample only the verified two-cascade layout and only its near slice.
        if(!ReadAt(light,0x190,mapCount) || mapCount!=2 || !ReadAt(light,0x1a8,size) || size!=mapCount ||
            !ReadAt(light,0x198,maps) || !ReadAt(light,0x250,splits) ||
            !FiniteRange(splits,2,13.f,1e6f) || splits[1]<=splits[0] || !ReadAt(maps,0,matrix) ||
            !ProjectOutdoorSunProbes(out.key,matrix,out.probes) || !ReadAt(maps,0x50,target) || target!=6 ||
            !ReadAt(maps,0x54,out.slice) || out.slice!=0)return false;
        const auto* manager=RE::BSGraphics::RenderTargetManager::GetSingleton();
        const auto* renderer=RE::BSGraphics::GetRendererData();
        ID3D11DeviceContext* liveContext{};
        if(!renderer || !manager || !ReadAt(renderer,offsetof(RE::BSGraphics::RendererData,context),liveContext) || liveContext!=context ||
            !ReadAt(manager,offsetof(RE::BSGraphics::RenderTargetManager,depthStencilTargetID)+target*sizeof(unsigned),out.slot) ||
            out.slot>=std::size(renderer->depthStencilTargets))return false;
        out.renderer=renderer;
        std::uint32_t frameAfter{};const void* sceneAfter{};
        return ReadAt(address,0x40,frameAfter) && frameAfter==out.key.frame &&
            ReadAt(address,0,sceneAfter) && sceneAfter==scene && RE::Main::WorldRootCamera()==camera;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

struct GpuState {
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11DeviceContext1> rangedContext;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11UnorderedAccessView> output;
    ComPtr<ID3D11ShaderResourceView> visibility;
    OutdoorSunLatch latch;
    std::uint64_t epoch{};
    std::uint32_t lastCompositorFrame{};
    bool armed{},reported{};
};
// CPU / GPU submit and consume never cross render threads. An owned context
// prevents a recycled raw address from inheriting resources from an old device.
thread_local GpuState gpu;
constexpr char sampleShader[]=R"hlsl(
Texture2DArray<float> shadowDepth : register(t0);
SamplerComparisonState shadowCompare : register(s0);
RWStructuredBuffer<float> visibility : register(u0);
cbuffer Anchors : register(b0) { float4 points[3]; }
bool usable(float4 p,float2 margin,uint count) {
    return p.w<count && all(p.xy>=margin) && all(p.xy<=1.-margin);
}
float sampleVisibility(float4 p,float2 margin,uint count) {
    float3 coord=float3(p.xy,p.w);
#define TAP(x,y) shadowDepth.SampleCmpLevelZero(shadowCompare,coord,p.z,int2(x,y))
    // Same-frame tent-like filtering for thin moving shadows. Keep the
    // original receiver and stock comparison; shrink the footprint near
    // the atlas edge instead of clamping or sampling over its boundary.
    if (usable(p,4.*margin,count)) {
#define ROW7(y) (TAP(-3,y)+6.*TAP(-2,y)+15.*TAP(-1,y)+20.*TAP(0,y)+15.*TAP(1,y)+6.*TAP(2,y)+TAP(3,y))
        return (ROW7(-3)+6.*ROW7(-2)+15.*ROW7(-1)+20.*ROW7(0)
            +15.*ROW7(1)+6.*ROW7(2)+ROW7(3))/4096.;
#undef ROW7
    }
    if (usable(p,3.*margin,count)) {
#define ROW5(y) (TAP(-2,y)+4.*TAP(-1,y)+6.*TAP(0,y)+4.*TAP(1,y)+TAP(2,y))
        return (ROW5(-2)+4.*ROW5(-1)+6.*ROW5(0)+4.*ROW5(1)+ROW5(2))/256.;
#undef ROW5
    }
    float base=shadowDepth.SampleCmpLevelZero(shadowCompare,coord,p.z);
    if (!usable(p,2.*margin,count)) return base;
    float axial=TAP(-1,0)+TAP(1,0)+TAP(0,-1)+TAP(0,1);
    float diagonals=TAP(-1,-1)+TAP(-1,1)+TAP(1,-1)+TAP(1,1);
#undef TAP
    return (4.*base+2.*axial+diagonals)/16.;
}
[numthreads(1,1,1)] void main() {
    uint w,h,n; shadowDepth.GetDimensions(w,h,n);
    float2 margin=1./max(float2(w,h),1.);
    // Missing center keeps the previous unshadowed response. A partial
    // span is also ambiguous: both sides then use the measured center.
    float center=1., left=1., right=1.;
    if (w && h && usable(points[0],margin,n)) {
        center=sampleVisibility(points[0],margin,n);left=right=center;
        if (usable(points[1],margin,n) && usable(points[2],margin,n)) {
            left=sampleVisibility(points[1],margin,n);right=sampleVisibility(points[2],margin,n);
        }
    }
    visibility[0]=center;visibility[1]=left;visibility[2]=right;
})hlsl";

bool MakeResources(GpuState& state) noexcept {
    auto* ctx=state.context.Get();
    if(ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
    ctx->QueryInterface(IID_PPV_ARGS(&state.rangedContext));
    ComPtr<ID3D11Device> device;ctx->GetDevice(&device);
    if(!device || device->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0)return false;
    ComPtr<ID3DBlob> code;
    if(FAILED(D3DCompile(sampleShader,sizeof(sampleShader)-1,"OutdoorSun",nullptr,nullptr,"main","cs_5_0",0,0,&code,nullptr)) ||
        FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&state.shader)))return false;
    D3D11_BUFFER_DESC b{};b.ByteWidth=3*16;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    if(FAILED(device->CreateBuffer(&b,nullptr,&state.constants)))return false;
    b.ByteWidth=3*sizeof(float);b.BindFlags=D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE;
    b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;b.StructureByteStride=sizeof(float);
    ComPtr<ID3D11Buffer> result;
    if(FAILED(device->CreateBuffer(&b,nullptr,&result)))return false;
    D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;u.Buffer.NumElements=3;
    D3D11_SHADER_RESOURCE_VIEW_DESC s{};s.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;s.Buffer.NumElements=3;
    return SUCCEEDED(device->CreateUnorderedAccessView(result.Get(),&u,&state.output)) &&
        SUCCEEDED(device->CreateShaderResourceView(result.Get(),&s,&state.visibility));
}

// Leave the stock compute slots, UAV counter, ranged CB and dynamic linkage
// exactly as found. No OM, render-target, pixel shader or depth state changes.
void Dispatch(const Anchor& source,unsigned slice,ID3D11ShaderResourceView* view,ID3D11SamplerState* sampler) noexcept {
    auto* ctx=gpu.context.Get();
    ComPtr<ID3D11ComputeShader> oldShader;
    std::array<ID3D11ClassInstance*,D3D11_SHADER_MAX_INTERFACES> classes{};UINT count=UINT(classes.size());
    ctx->CSGetShader(&oldShader,classes.data(),&count);
    ComPtr<ID3D11ShaderResourceView> oldView;ctx->CSGetShaderResources(0,1,&oldView);
    ComPtr<ID3D11UnorderedAccessView> oldUav;ctx->CSGetUnorderedAccessViews(0,1,&oldUav);
    ComPtr<ID3D11SamplerState> oldSampler;ctx->CSGetSamplers(0,1,&oldSampler);
    ComPtr<ID3D11Buffer> oldCB;UINT first{},num{};
    if(gpu.rangedContext)gpu.rangedContext->CSGetConstantBuffers1(0,1,&oldCB,&first,&num);
    else ctx->CSGetConstantBuffers(0,1,&oldCB);
    float params[3][4]{};
    for(unsigned i=0;i<source.probes.size();++i) {
        std::copy(source.probes[i].begin(),source.probes[i].end(),params[i]);
        params[i][3]=float(slice);
    }
    auto* cb=gpu.constants.Get();auto* uav=gpu.output.Get(); constexpr UINT keep=~0u;
    ctx->UpdateSubresource(cb,0,nullptr,params,0,0);
    ctx->CSSetShader(gpu.shader.Get(),nullptr,0);
    ctx->CSSetShaderResources(0,1,&view);ctx->CSSetSamplers(0,1,&sampler);
    ctx->CSSetConstantBuffers(0,1,&cb);ctx->CSSetUnorderedAccessViews(0,1,&uav,&keep);
    ctx->Dispatch(1,1,1);
    uav=oldUav.Get();ctx->CSSetUnorderedAccessViews(0,1,&uav,&keep);
    ctx->CSSetShaderResources(0,1,oldView.GetAddressOf());ctx->CSSetSamplers(0,1,oldSampler.GetAddressOf());
    if(gpu.rangedContext && oldCB)gpu.rangedContext->CSSetConstantBuffers1(0,1,oldCB.GetAddressOf(),&first,&num);
    else ctx->CSSetConstantBuffers(0,1,oldCB.GetAddressOf());
    ctx->CSSetShader(oldShader.Get(),classes.data(),count);
    for(auto* instance:classes)if(instance)instance->Release();
}

void ObserveStockSun(void* pass) noexcept {
    if(!gpu.armed || gpu.epoch!=session.load(std::memory_order_acquire))return;
    gpu.latch.Discard();
    // No dispatch when the overlay stopped drawing. There is no timer or
    // previous-frame visibility fallback if the producer/consumer miss.
    static REL::Relocation<const std::byte*> worldState{REL::ID(2712479)};
    std::uint32_t frame{};
    if(!ReadAt(worldState.get(),0x40,frame) || frame-gpu.lastCompositorFrame!=1u)return;
    auto* ctx=gpu.context.Get();Anchor a{};
    if(!ReadAnchor(pass,ctx,a) || a.key.frame!=frame || !gpu.latch.Begin(a.key))return;
    // Use the owning SRV returned by the stock draw, not a borrowed engine
    // COM pointer. Its identity must match the renderer's mapped depth target.
    ID3D11ShaderResourceView* expected{};
    if(!ReadAt(a.renderer,offsetof(RE::BSGraphics::RendererData,depthStencilTargets)+
        a.slot*sizeof(RE::BSGraphics::DepthStencilTarget)+offsetof(RE::BSGraphics::DepthStencilTarget,srViewDepth),expected) || !expected)return;
    ComPtr<ID3D11ShaderResourceView> view;ctx->PSGetShaderResources(5,1,&view);
    if(view.Get()!=expected)return;
    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};view->GetDesc(&desc);
    if(desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2DARRAY || desc.Format!=DXGI_FORMAT_R16_UNORM ||
        desc.Texture2DArray.MostDetailedMip || a.slice<desc.Texture2DArray.FirstArraySlice ||
        a.slice-desc.Texture2DArray.FirstArraySlice>=desc.Texture2DArray.ArraySize)return;
    ComPtr<ID3D11SamplerState> sampler;ctx->PSGetSamplers(5,1,&sampler);
    if(!sampler)return;
    D3D11_SAMPLER_DESC cmp{};sampler->GetDesc(&cmp);
    if(cmp.ComparisonFunc!=D3D11_COMPARISON_LESS || !D3D11_DECODE_IS_COMPARISON_FILTER(cmp.Filter))return;
    ComPtr<ID3D11DepthStencilView> dsv;ctx->OMGetRenderTargets(0,nullptr,&dsv);
    if(dsv) {
        ComPtr<ID3D11Resource> depth,input;
        dsv->GetResource(&depth);view->GetResource(&input);
        if(depth==input)return;
    }
    Dispatch(a,a.slice-desc.Texture2DArray.FirstArraySlice,view.Get(),sampler.Get());
    gpu.latch.Publish();
}

void DrawPassHook(void* pass,unsigned technique,bool flag) {
    const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    originalDraw(pass,technique,flag);
    if(caller==sunReturns[0] || caller==sunReturns[1])ObserveStockSun(pass);
}

bool InstallStockObserver() noexcept {
    if(REX::FModule::GetExecutingModule().GetFileVersion()!=REL::Version{1,11,240,0})return false;
    static REL::Relocation<unsigned char*> draw{REL::ID(2318699)}, deferred{REL::ID(2318312)};
    constexpr unsigned char body[]{0x40,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x48,0x83,0xec,0x20};
    constexpr unsigned char callA[]{0xe8,0x86,0x98,0x02,0};
    constexpr unsigned char callB[]{0xe8,0x14,0x97,0x02,0};
    if(!Fingerprint(draw.get(),0,body) || !Fingerprint(deferred.get(),0x1305,callA) ||
        !Fingerprint(deferred.get(),0x1477,callB))return false;
    sunReturns[0]=reinterpret_cast<std::uintptr_t>(deferred.get()+0x130a);
    sunReturns[1]=reinterpret_cast<std::uintptr_t>(deferred.get()+0x147c);
    const auto init=MH_Initialize();
    if(init!=MH_OK && init!=MH_ERROR_ALREADY_INITIALIZED)return false;
    if(MH_CreateHook(draw.get(),reinterpret_cast<void*>(&DrawPassHook),reinterpret_cast<void**>(&originalDraw))!=MH_OK)return false;
    if(MH_EnableHook(draw.get())==MH_OK)return true;
    MH_RemoveHook(draw.get());originalDraw=nullptr;return false;
}
} // namespace

ID3D11ShaderResourceView* TakeOutdoorSunVisibility(ID3D11DeviceContext* ctx,const EnvironmentLightingSample& e,bool eligible) noexcept {
    const auto epoch=session.load(std::memory_order_acquire);
    if(gpu.epoch!=epoch || gpu.context.Get()!=ctx)gpu={};
    if(!eligible || !ctx || !e.valid || !e.camera.outdoors || !e.sunValid || !e.sunIdentity) {
        gpu.armed=false;gpu.latch={};return nullptr;
    }
    static const bool installed=[] {
        const bool ok=InstallStockObserver();
        REX::INFO("outdoor sun: stock draw observer installed={}",ok);return ok;
    }();
    if(!installed)return nullptr;
    if(!gpu.context) {
        gpu.epoch=epoch;gpu.context=ctx;
        if(!MakeResources(gpu))REX::WARN("outdoor sun: GPU resources unavailable; preserving unshadowed sun");
    }
    gpu.armed=bool(gpu.visibility);
    gpu.lastCompositorFrame=e.engineFrame;
    if(!gpu.armed)return nullptr;
    OutdoorSunFrame key{e.engineFrame,e.sceneIdentity,e.cameraIdentity,e.sunIdentity,e.eye};
    std::memcpy(key.rows.data(),e.camera.rows,sizeof e.camera.rows);
    if(!gpu.latch.Take(key))return nullptr;
    if(!gpu.reported) {gpu.reported=true;REX::INFO("outdoor sun: matching stock visibility bound to visor materials");}
    return gpu.visibility.Get();
}

void ResetOutdoorSunVisibility() noexcept {
    session.fetch_add(1,std::memory_order_acq_rel);
    gpu={};
}
} // namespace ovl
#else
namespace ovl {
ID3D11ShaderResourceView* TakeOutdoorSunVisibility(ID3D11DeviceContext*,const EnvironmentLightingSample&,bool) noexcept {return nullptr;}
void ResetOutdoorSunVisibility() noexcept {}
} // namespace ovl
#endif

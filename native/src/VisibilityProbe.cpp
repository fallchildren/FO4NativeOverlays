#include "VisibilityProbe.h"
#include "PipelineState.h"
#include "Settings.h"
#include "MovementInputs.h"
#include "EngineSwapChain.h"
#include "REX/LOG.h"
#include <d3dcompiler.h>
#include <chrono>
#include <sstream>

namespace ovl {
namespace {
double Now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
constexpr const char* trigger = paths::visibilityProbe;
// GetResource/GetDesc are CPU queries; never map/copy a game render target.
void Resource(std::ostringstream& s, ID3D11Resource* r) {
    s << "resource=" << r;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> t;
    if (r && SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&t)))) {
        D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        s << " tex=" << d.Width << 'x' << d.Height << " fmt=" << unsigned(d.Format)
          << " mips=" << d.MipLevels << " array=" << d.ArraySize << " msaa=" << d.SampleDesc.Count;
    }
}
}
void VisibilityProbe::Reset() {
    _active=_armed=_sample=_seenStamp=_markerFailed=_markerDrawn=false;
    _nextPoll=_until=_nextSample=_nextPresent=0;
    _ui=_present=_previousPresentUI=_sampleSerial=0;
    submitted=hidden=unready=badTexture=glassSkip=mapFailed=0;outcome="not-entered";
    _vs.Reset();_ps.Reset();_raster.Reset();_depth.Reset();_markerDevice.Reset();
}
void VisibilityProbe::Poll(bool drawable) {
    if(!GetRuntimeSettings().diagnostics) { _active=_armed=_sample=false;return; }
    const double now=Now();
    if (now>=_nextPoll) {
        _nextPoll=now+1;
        std::error_code ec;const auto stamp=std::filesystem::last_write_time(trigger,ec);
        if (ec) {
            if (_active || _armed) REX::INFO("[visibility-probe] disabled (trigger absent/unreadable)");
            _active=_armed=_seenStamp=false;
        } else if (!_seenStamp || stamp!=_stamp) {
            _seenStamp=true;_stamp=stamp;_armed=true;_active=false;_markerFailed=false;
            REX::INFO("[visibility-probe] armed; waiting for drawable overlay; 180s limit, 2Hz trace");
        }
    }
    if (_armed && drawable) {
        _armed=false;_active=true;_until=now+180;_nextSample=_nextPresent=0;
        REX::INFO("[visibility-probe] START; independent magenta/cyan rectangle; no late overlay draw");
    }
    if (_active && now>=_until) {
        _active=false;
        REX::INFO("[visibility-probe] END (180s limit); touch trigger to rearm");
    }
    if (_active && drawable) RequestVisibilityViewSample();
}
void VisibilityProbe::Begin(bool drawable, ID3D11DeviceContext* c) {
    ++_ui;Poll(drawable);
    submitted=hidden=unready=badTexture=glassSkip=mapFailed=0;
    outcome="entered";_markerDrawn=false;
    const double now=Now();_sample=_active && now>=_nextSample;
    if (_sample) {
        _nextSample=now+.5;++_sampleSerial;
        Stage("ui-entry",c);
    }
}
void VisibilityProbe::Finish(ID3D11DeviceContext* c) {
    if (!Sampling()) return;
    REX::INFO("[visibility-probe] sample={} ui={} present={} result={} submitted={} hidden={} unready={} badTexture={} glassSkip={} mapFailed={} markerSubmitted={}",
              _sampleSerial,_ui,_present,outcome,submitted,hidden,unready,badTexture,glassSkip,mapFailed,_markerDrawn);
    Stage("ui-after-overlay-restored",c);
}
void VisibilityProbe::Present(bool drawable, ID3D11DeviceContext* c, ID3D11RenderTargetView* engineOutput) {
    ++_present;Poll(drawable);
    const double now=Now();
    if (_active && (_sample || now>=_nextPresent)) {
        _nextPresent=now+.5;
        REX::INFO("[visibility-probe] present-check uiCallsSincePreviousPresent={} lastResult={} lastSubmitted={} lastMarkerSubmitted={}",
                  _ui-_previousPresentUI,outcome,submitted,_markerDrawn);
        Stage("present-checkpoint",c,true);
        std::ostringstream output;output << "rtv=" << engineOutput;
        if(engineOutput) {
            D3D11_RENDER_TARGET_VIEW_DESC d{};engineOutput->GetDesc(&d);
            Microsoft::WRL::ComPtr<ID3D11Resource> r;engineOutput->GetResource(&r);
            output << " viewFmt=" << unsigned(d.Format) << " viewDim=" << unsigned(d.ViewDimension) << ' ';Resource(output,r.Get());
            if(d.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D)output << " mip=" << d.Texture2D.MipSlice;
        }
        REX::INFO("[visibility-probe] present-engine-output {}",output.str());
    }
    _previousPresentUI=_ui;_sample=false;
}
void VisibilityProbe::Stage(const char* name, ID3D11DeviceContext* c, bool force) {
    if (!_active || (!force && !_sample)) return;
    const auto view=ReadVisibilityViewSample();
    REX::INFO("[visibility-probe] sample={} ui={} present={} stage={} viewValid={} age={:.3f} hour={:.3f} pos=({:.1f},{:.1f},{:.1f}) yaw={:.4f} pitch={:.4f} cell={:08X} weather={:08X} menu={}",
              _sampleSerial,_ui,_present,name,view.valid,view.timestamp>0?Now()-view.timestamp:-1.,view.hour,
              view.x,view.y,view.z,view.yaw,view.pitch,view.cell,view.weather,view.menu);
    if (!c) {REX::INFO("[visibility-probe] stage={} context=null",name);return;}
    std::ostringstream s;s << "stage=" << name << " context=" << c;
    ID3D11RenderTargetView* rt[8]{};
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> dsv;
    c->OMGetRenderTargets(8,rt,&dsv);
    if(std::string_view(name)=="ui-entry") {
        const auto engine=ReadEngineTargetTrace(rt[0]);
        std::string logical;
        for(unsigned n=0;n<100;++n)if((n<64?engine.incomingLogicalLow>>(n):engine.incomingLogicalHigh>>(n-64))&1) {
            if(!logical.empty())logical+=',';
            logical+=std::to_string(n);
        }
        if(logical.empty())logical="none";
        const char* match=!rt[0]?"none":!engine.available?"unavailable":
            rt[0]==engine.sceneRTV?"scene":rt[0]==engine.refractionRTV?"refraction":"other";
        REX::INFO("[visibility-probe] engine-targets sample={} ui={} present={} layoutVerified={} available={} sceneLogical=1 scenePhysical={} sceneRTV={:p} refractionLogical=14 refractionPhysical={} refractionRTV={:p} incoming={} incomingLogical={} imageSpaceEnabled={} refractionActive={}",
            _sampleSerial,_ui,_present,engine.layoutVerified,engine.available,
            engine.scenePhysical,engine.sceneRTV,engine.refractionPhysical,engine.refractionRTV,
            match,logical,engine.imageSpaceEnabled,engine.refractionActive);
    }
    for(unsigned n=0;n<8;++n) if(rt[n]) {
        D3D11_RENDER_TARGET_VIEW_DESC d{};rt[n]->GetDesc(&d);
        Microsoft::WRL::ComPtr<ID3D11Resource> r;rt[n]->GetResource(&r);
        s << " RT" << n << '=' << rt[n] << " viewFmt=" << unsigned(d.Format)
          << " viewDim=" << unsigned(d.ViewDimension) << ' ';Resource(s,r.Get());
        if(d.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D)s << " mip=" << d.Texture2D.MipSlice;
        else if(d.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2DARRAY)
            s << " mip=" << d.Texture2DArray.MipSlice << " first=" << d.Texture2DArray.FirstArraySlice << " count=" << d.Texture2DArray.ArraySize;
        rt[n]->Release();
    }
    Microsoft::WRL::ComPtr<ID3D11Predicate> predicate;BOOL predicateValue{};
    c->GetPredication(&predicate,&predicateValue);
    s << " dsv=" << dsv.Get() << " predicate=" << predicate.Get() << " predicateValue=" << predicateValue;
    D3D11_VIEWPORT vp[16]{};UINT count=16;c->RSGetViewports(&count,vp);
    s << " viewports=" << count;
    for(unsigned n=0;n<count;++n)s << " vp" << n << "=(" << vp[n].TopLeftX << ',' << vp[n].TopLeftY << ',' << vp[n].Width << ',' << vp[n].Height << ',' << vp[n].MinDepth << ',' << vp[n].MaxDepth << ')';
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs;Microsoft::WRL::ComPtr<ID3D11PixelShader> ps;
    Microsoft::WRL::ComPtr<ID3D11GeometryShader> gs;Microsoft::WRL::ComPtr<ID3D11HullShader> hs;Microsoft::WRL::ComPtr<ID3D11DomainShader> ds;
    c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
    s << " VS=" << vs.Get() << " PS=" << ps.Get() << " GS=" << gs.Get() << " HS=" << hs.Get() << " DS=" << ds.Get();
    Microsoft::WRL::ComPtr<ID3D11Buffer> vcb,pcb;c->VSGetConstantBuffers(0,1,&vcb);c->PSGetConstantBuffers(0,1,&pcb);
    s << " VSb0=" << vcb.Get() << " PSb0=" << pcb.Get();
    for(unsigned n=0;n<4;++n) {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;c->PSGetShaderResources(n,1,&srv);
        s << " PSt" << n << '=' << srv.Get();
        if(srv) {
            D3D11_SHADER_RESOURCE_VIEW_DESC d{};srv->GetDesc(&d);
            Microsoft::WRL::ComPtr<ID3D11Resource> r;srv->GetResource(&r);
            s << " viewFmt=" << unsigned(d.Format) << " viewDim=" << unsigned(d.ViewDimension) << ' ';Resource(s,r.Get());
        }
    }
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend;float factor[4]{};UINT mask{};c->OMGetBlendState(&blend,factor,&mask);
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depth;UINT stencil{};c->OMGetDepthStencilState(&depth,&stencil);
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster;c->RSGetState(&raster);
    s << " blend=" << blend.Get() << " sampleMask=" << mask << " depth=" << depth.Get() << " stencil=" << stencil << " raster=" << raster.Get();
    REX::INFO("[visibility-probe] bindings sample={} ui={} present={} {}",_sampleSerial,_ui,_present,s.str());
}
void VisibilityProbe::Layer(ID3D11DeviceContext* c,int handle,const char* texture,const float* rect,float alpha) {
    ++submitted;
    if (!Sampling() || submitted>4) return; // bounded even with many owners
    REX::INFO("[visibility-probe] layer ui={} ordinal={} handle={} texture={} rect=({:.4f},{:.4f},{:.4f},{:.4f}) alpha={:.4f}",
              _ui,submitted,handle,texture,rect[0],rect[1],rect[2],rect[3],alpha);
    Stage("layer-submit",c);
}
bool VisibilityProbe::Marker(ID3D11DeviceContext* c, ID3D11RenderTargetView* target,unsigned w,unsigned h) {
    if (!_active || !c || !target || w<32 || h<32)return false;
    Microsoft::WRL::ComPtr<ID3D11Device> device;c->GetDevice(&device);
    if(device.Get()!=_markerDevice.Get()) {
        _vs.Reset();_ps.Reset();_raster.Reset();_depth.Reset();_markerFailed=false;_markerDevice=device;
    }
    if(_markerFailed)return false;
    if(!_vs) {
        constexpr char source[]=R"(
struct O {float4 p:SV_POSITION;float2 uv:TEXCOORD0;};
O VS(uint id:SV_VertexID){O o;float2 uv=float2(id&1,id>>1);o.p=float4(uv.x*2-1,1-uv.y*2,0,1);o.uv=uv;return o;}
float4 PS(O i):SV_TARGET {if(any(i.uv<.06)||any(i.uv>.94))return float4(1,1,1,1);return i.uv.x<.5?float4(1,0,1,1):float4(0,1,1,1);}
)";
        Microsoft::WRL::ComPtr<ID3DBlob> vs,ps,error;
        HRESULT hr=D3DCompile(source,sizeof(source)-1,"visibility-marker",nullptr,nullptr,"VS","vs_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&vs,&error);
        if(SUCCEEDED(hr))hr=D3DCompile(source,sizeof(source)-1,"visibility-marker",nullptr,nullptr,"PS","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&ps,&error);
        if(SUCCEEDED(hr))hr=device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&_vs);
        if(SUCCEEDED(hr))hr=device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&_ps);
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
        if(SUCCEEDED(hr))hr=device->CreateRasterizerState(&rd,&_raster);
        D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthFunc=D3D11_COMPARISON_ALWAYS;
        if(SUCCEEDED(hr))hr=device->CreateDepthStencilState(&dd,&_depth);
        if(FAILED(hr)) {
            _vs.Reset();_markerFailed=true;
            REX::WARN("[visibility-probe] marker creation failed HRESULT={:08X}",unsigned(hr));return false;
        }
    }
    PipelineState saved(c);
    c->OMSetRenderTargets(1,&target,nullptr);c->OMSetBlendState(nullptr,nullptr,~0u);
    c->OMSetDepthStencilState(_depth.Get(),0);c->RSSetState(_raster.Get());
    const D3D11_VIEWPORT vp{w*.40f,h*.40f,w*.20f,h*.20f,0,1};c->RSSetViewports(1,&vp);
    c->IASetInputLayout(nullptr);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    c->GSSetShader(nullptr,nullptr,0);c->HSSetShader(nullptr,nullptr,0);c->DSSetShader(nullptr,nullptr,0);
    c->VSSetShader(_vs.Get(),nullptr,0);c->PSSetShader(_ps.Get(),nullptr,0);
    // Deliberately inherit predication, just like the existing compositor.
    // Trace records it; this diagnostic does not silently apply a possible fix.
    c->Draw(4,0);_markerDrawn=true;
    return true;
}
}

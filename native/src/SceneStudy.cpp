#include "SceneStudy.h"
#include <shlobj.h>
#include <d3dcompiler.h>
#include "PipelineState.h"
#include <array>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace ovl {
namespace {
unsigned Bpp(DXGI_FORMAT f) {
    switch(f) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT:return 16;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:return 8;
    case DXGI_FORMAT_R11G11B10_FLOAT:case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:return 4;
    default:return 0;
    }
}
std::string Quote(const std::string& value) {
    std::ostringstream s;s<<'"';
    for(unsigned char c:value) {
        if(c=='"'||c=='\\')s<<'\\'<<c;
        else if(c<32)s<<"\\u"<<std::hex<<std::setw(4)<<std::setfill('0')<<unsigned(c);
        else s<<c;
    }
    s<<'"';return s.str();
}
}
void SceneStudy::Reset() noexcept {
    jobs_.clear();planeView_.Reset();plane_.Reset();noBlend_.Reset();
    owner_.clear();layers_=orderStages_=entryWidth_=entryHeight_=0;bytes_=0;armedFrame_=order_=inner_=markerTrial_=painted_=false;
}
bool SceneStudy::Queue(ID3D11Device* device,ID3D11DeviceContext* context,ID3D11Texture2D* source,DXGI_FORMAT format,const std::string& name) {
    D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);
    const unsigned bpp=Bpp(format);
    if(!bpp||desc.SampleDesc.Count!=1||desc.ArraySize!=1||desc.MipLevels!=1||
       !desc.Width||!desc.Height||desc.Width>2048||desc.Height>2048)return false;
    const size_t size=size_t(desc.Width)*desc.Height*bpp;
    // Include the reusable RGBA plane allocation in the one-shot budget.
    if(jobs_.size()>=(order_?4u:3u)||bytes_+size+(order_?0:size_t(width_)*height_*16)>128u*1024u*1024u)return false;
    desc.BindFlags=0;desc.MiscFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Job job;job.path=folder_/(name+".dds");job.width=desc.Width;job.height=desc.Height;job.bpp=bpp;job.format=format;
    if(FAILED(device->CreateTexture2D(&desc,nullptr,&job.texture)))return false;
    context->CopyResource(job.texture.Get(),source);
    jobs_.push_back(std::move(job));bytes_+=size;return true;
}
void SceneStudy::Poll(ID3D11DeviceContext* context,bool diagnostics) noexcept {
    try {
        const auto now=GetTickCount64();
        if(!jobs_.empty()) {
            if(now>deadline_)throw std::runtime_error("readback deadline expired");
            // Never join checkpoints from two frame submissions if Present was missed.
            if(order_&&armedFrame_)throw std::runtime_error("frame-order capture did not reach Present");
            // No blocking GPU wait. Retain the bounded batch until all copies
            // are ready; never retry a disk write or map failure indefinitely.
            for(auto& job:jobs_) {
                D3D11_MAPPED_SUBRESOURCE map{};
                const auto hr=context->Map(job.texture.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&map);
                if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return;
                if(FAILED(hr))throw std::runtime_error("staging map failed");
                context->Unmap(job.texture.Get(),0);
            }
            for(auto& job:jobs_) {
                D3D11_MAPPED_SUBRESOURCE map{};
                if(FAILED(context->Map(job.texture.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&map)))throw std::runtime_error("ready staging map failed");
                try {
                    std::array<unsigned,37> header{};
                    header[0]=0x20534444;header[1]=124;header[2]=0x100f;header[3]=job.height;header[4]=job.width;
                    header[5]=job.width*job.bpp;header[19]=32;header[20]=4;header[21]=0x30315844;header[27]=0x1000;
                    header[32]=job.format;header[33]=3;header[35]=1;
                    std::ofstream file(job.path,std::ios::binary);file.exceptions(std::ios::failbit|std::ios::badbit);
                    file.write(reinterpret_cast<const char*>(header.data()),sizeof(header));
                    for(unsigned y=0;y<job.height;++y)file.write(static_cast<const char*>(map.pData)+size_t(y)*map.RowPitch,job.width*job.bpp);
                    file.close();
                } catch(...) {context->Unmap(job.texture.Get(),0);throw;}
                context->Unmap(job.texture.Get(),0);
            }
            std::ofstream done(folder_/"complete.txt");done.exceptions(std::ios::failbit|std::ios::badbit);done<<"All queued DDS readbacks saved. Compare metadata and layer alpha before drawing conclusions.\n";done.close();
            status_="saved "+folder_.string();Reset();
        }
        if(!diagnostics)return;
        if(root_.empty()) {
            wchar_t path[MAX_PATH]{};
            if(FAILED(SHGetFolderPathW(nullptr,CSIDL_PERSONAL,nullptr,SHGFP_TYPE_CURRENT,path)))return;
            root_=std::filesystem::path(path)/L"My Games/Fallout4/F4SE/NativeOverlays-captures";
        }
        const bool busy=!jobs_.empty()||armedFrame_;
        bool fileRequest=false,orderRequest=false,innerRequest=false,markerRequest=false;
        if(now>=pollAt_) {
            pollAt_=now+1000;std::error_code ec;
            const auto arm=root_/"ARM";
            marker_=std::filesystem::is_regular_file(arm,ec)&&!ec;
            if(policy_.Ready(marker_,busy,now)) {
                for(const char* trigger:{"MARK","INNER","ORDER","REQUEST"}) {
                  const auto request=root_/trigger;
                  if(std::filesystem::is_regular_file(std::filesystem::symlink_status(request,ec))&&!ec) {
                    const auto written=std::filesystem::last_write_time(request,ec);
                    if(!ec) {
                        const auto age=std::filesystem::file_time_type::clock::now()-written;
                        const bool fresh=age>=decltype(age)::zero()&&age<=std::chrono::seconds(15);
                        if(std::filesystem::remove(request,ec)&&!ec) {
                            if(fresh) {
                                fileRequest=policy_.Accept(marker_,busy,now);
                                markerRequest=fileRequest && trigger[0]=='M';
                                innerRequest=markerRequest || (fileRequest && trigger[0]=='I');
                                orderRequest=innerRequest || (fileRequest && trigger[0]=='O');
                            } else status_=std::string("discarded stale ")+trigger;
                        }
                    }
                  }
                  if(fileRequest)break;
                }
            }
        }
        DWORD pid{};GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        const bool keyRequest=policy_.Trigger(marker_,pid==GetCurrentProcessId(),(GetAsyncKeyState(VK_F12)&0x8000)!=0,busy||fileRequest,now);
        if(fileRequest||keyRequest) {
            armedFrame_=true;order_=orderRequest;inner_=innerRequest;markerTrial_=markerRequest;deadline_=now+10000;
            status_=markerRequest?"armed by MARK (one-frame output marker)":innerRequest?"armed by INNER (inside Render_UI)":orderRequest?"armed by ORDER (frame checkpoints)":fileRequest?"armed by REQUEST (maximum four per process)":"armed by F12 (maximum four per process)";
        }
        if(armedFrame_&&now>deadline_) {armedFrame_=order_=inner_=markerTrial_=false;status_="expired without a visible supported layer";}
    } catch(const std::exception& e) {Reset();status_=std::string("failed: ")+e.what();}
    catch(...) {Reset();status_="failed: unexpected capture error";}
}
bool SceneStudy::PaintInnerMarker(ID3D11DeviceContext* context,ID3D11RenderTargetView* target,unsigned branch) noexcept {
    if(!WantsInnerMarker()||painted_||!context||!target||branch!=1||entryWidth_<128||entryHeight_<72)return false;
    D3D11_RENDER_TARGET_VIEW_DESC view{};target->GetDesc(&view);
    if(view.Format!=DXGI_FORMAT_R8G8B8A8_UNORM||view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||view.Texture2D.MipSlice!=0)return false;
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;target->GetResource(&resource);
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if(!resource||FAILED(resource.As(&texture)))return false;
    D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
    if(entryWidth_>desc.Width||entryHeight_>desc.Height||desc.ArraySize!=1||desc.SampleDesc.Count!=1)return false;
    const auto x=[&](unsigned perMille){return LONG(entryWidth_*perMille/1000);};
    const auto y=[&](unsigned perMille){return LONG(entryHeight_*perMille/1000);};
    const D3D11_RECT rects[]{{x(540),y(555),x(555),y(574)}, {x(85),y(905),x(145),y(931)}};
    // D3D11.1 ClearView did not pass the subrect test on Wine. Use the same
    // scoped pipeline strategy as the existing visibility marker instead.
    constexpr char source[]=R"(
float4 VS(uint id:SV_VertexID):SV_Position {return float4((id&1)*2.0-1.0,1.0-(id>>1)*2.0,0,1);}
float4 PS():SV_Target {return float4(.35,.35,.35,1);}
)";
    Microsoft::WRL::ComPtr<ID3D11Device> device,targetDevice;context->GetDevice(&device);target->GetDevice(&targetDevice);
    if(device.Get()!=targetDevice.Get())return false;
    Microsoft::WRL::ComPtr<ID3DBlob> vsCode,psCode;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depth;
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthFunc=D3D11_COMPARISON_ALWAYS;
    if(FAILED(D3DCompile(source,sizeof(source)-1,"inner-marker",nullptr,nullptr,"VS","vs_5_0",0,0,&vsCode,nullptr))||
       FAILED(D3DCompile(source,sizeof(source)-1,"inner-marker",nullptr,nullptr,"PS","ps_5_0",0,0,&psCode,nullptr))||
       FAILED(device->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs))||
       FAILED(device->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps))||
       FAILED(device->CreateRasterizerState(&rd,&raster))||FAILED(device->CreateDepthStencilState(&dd,&depth)))return false;
    PipelineState saved(context);
    context->OMSetRenderTargets(1,&target,nullptr);context->OMSetBlendState(nullptr,nullptr,~0u);
    context->OMSetDepthStencilState(depth.Get(),0);context->RSSetState(raster.Get());
    context->IASetInputLayout(nullptr);context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    context->GSSetShader(nullptr,nullptr,0);context->HSSetShader(nullptr,nullptr,0);context->DSSetShader(nullptr,nullptr,0);
    context->VSSetShader(vs.Get(),nullptr,0);context->PSSetShader(ps.Get(),nullptr,0);
    for(const auto& rect:rects) {
        const D3D11_VIEWPORT viewport{float(rect.left),float(rect.top),float(rect.right-rect.left),float(rect.bottom-rect.top),0,1};
        context->RSSetViewports(1,&viewport);context->Draw(4,0);
    }
    painted_=true;
    return true;
}
void SceneStudy::OrderStage(ID3D11DeviceContext* context,ID3D11RenderTargetView* target,unsigned stage,unsigned activeWidth,unsigned activeHeight,unsigned branch) noexcept {
    static constexpr const char* outerNames[]{"ui-entry-scene","ui-exit-scene","ui-exit-output","present-output"};
    static constexpr const char* innerNames[]{"ui-entry-scene","ui-inner-scene","ui-inner-output","present-output"};
    const auto& names=inner_ ? innerNames : outerNames;
    if(stage>=std::size(names)||(stage==0?!WantsOrder():!RecordingOrder())||!context||(orderStages_&(1u<<stage)))return;
    try {
        if(stage==0) {
            entryWidth_=activeWidth;entryHeight_=activeHeight;
            folder_=root_/("frame-order-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
            if(!std::filesystem::create_directories(folder_))throw std::runtime_error("frame-order directory collision");
        }
        orderStages_|=1u<<stage;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11Device> device,targetDevice;
        D3D11_RENDER_TARGET_VIEW_DESC view{};
        context->GetDevice(&device);
        if(target) {
            Microsoft::WRL::ComPtr<ID3D11Resource> resource;
            target->GetResource(&resource);target->GetDesc(&view);target->GetDevice(&targetDevice);
            if(resource && targetDevice.Get()==device.Get() && view.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D && view.Texture2D.MipSlice==0)
                resource.As(&texture);
        }
        const bool queued=texture && Queue(device.Get(),context,texture.Get(),view.Format,names[stage]);
        std::ofstream meta(folder_/(std::string(names[stage])+".json"));meta.exceptions(std::ios::failbit|std::ios::badbit);
        D3D11_TEXTURE2D_DESC desc{};if(texture)texture->GetDesc(&desc);
        meta<<"{\"available\":"<<(queued?"true":"false")<<",\"format\":"<<unsigned(view.Format)
            <<",\"width\":"<<desc.Width<<",\"height\":"<<desc.Height<<",\"activeWidth\":"<<activeWidth
            <<",\"activeHeight\":"<<activeHeight<<",\"branch\":"<<branch<<",\"markerPainted\":"<<(painted_?"true":"false")<<",\"tickMs\":"<<GetTickCount64()<<"}\n";meta.close();
        if((stage==0||stage==3||(inner_&&stage==1))&&!queued)throw std::runtime_error(std::string("required checkpoint unavailable: ")+names[stage]);
        if(stage==3) {
            if(inner_ && !(orderStages_&(1u<<1)))throw std::runtime_error("inner image-space checkpoint not reached");
            if(markerTrial_ && !painted_)throw std::runtime_error("one-frame marker unavailable for this branch/extent/context");
            armedFrame_=false;
        }
    } catch(const std::exception& e) {Reset();status_=std::string("failed: ")+e.what();}
    catch(...) {Reset();status_="failed: frame-order checkpoint";}
}
bool SceneStudy::Begin(ID3D11Device* device,ID3D11DeviceContext* context,ID3D11Texture2D* scene,DXGI_FORMAT format,bool linear,unsigned drawPoint) noexcept {
    if(!WantsScene()||!scene)return false;
    try {
        D3D11_TEXTURE2D_DESC desc{};scene->GetDesc(&desc);width_=desc.Width;height_=desc.Height;
        folder_=root_/("capture-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
        if(!std::filesystem::create_directories(folder_))throw std::runtime_error("capture directory collision");
        if(!Queue(device,context,scene,format,"scene"))throw std::runtime_error("unsupported scene or staging budget exceeded");
        std::ofstream meta(folder_/"scene.json");meta.exceptions(std::ios::failbit|std::ios::badbit);
        SYSTEMTIME utc{};GetSystemTime(&utc);
        meta<<"{\"utc\":\""<<utc.wYear<<'-'<<utc.wMonth<<'-'<<utc.wDay<<'T'<<utc.wHour<<':'<<utc.wMinute<<':'<<utc.wSecond<<"Z\",\"drawPoint\":"<<drawPoint<<",\"width\":"<<width_<<",\"height\":"<<height_<<",\"format\":"<<unsigned(format)<<",\"linear\":"<<(linear?"true":"false")<<",\"tickMs\":"<<GetTickCount64()<<"}\n";meta.close();
        desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=0;desc.BindFlags=D3D11_BIND_RENDER_TARGET;desc.MiscFlags=0;
        if(FAILED(device->CreateTexture2D(&desc,nullptr,&plane_))||FAILED(device->CreateRenderTargetView(plane_.Get(),nullptr,&planeView_)))throw std::runtime_error("RGBA plane allocation failed");
        D3D11_BLEND_DESC blend{};blend.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        if(FAILED(device->CreateBlendState(&blend,&noBlend_)))throw std::runtime_error("capture blend allocation failed");
        deadline_=GetTickCount64()+10000;return true;
    } catch(const std::exception& e) {Reset();status_=std::string("failed: ")+e.what();return false;}
    catch(...) {Reset();status_="failed: scene begin";return false;}
}
void SceneStudy::Layer(ID3D11Device* device,ID3D11DeviceContext* context,const std::string& owner,const std::string& texture,const void* constants,unsigned size) noexcept {
    if(!armedFrame_||!plane_||layers_>=2||(!owner_.empty()&&owner_!=owner))return;
    try {
        owner_=owner;
        // Re-run the exact bound shader/resources/constants to float RGBA with
        // blending off. It returns premultiplied foreground and its actual
        // alpha, even when the real game target cannot store alpha. Restore OM
        // targets, depth and blend before readback/allocation/file operations.
        std::array<ID3D11RenderTargetView*,8> targets{};ID3D11DepthStencilView* depth{};ID3D11BlendState* blend{};float factors[4]{};UINT mask{};
        context->OMGetRenderTargets(8,targets.data(),&depth);context->OMGetBlendState(&blend,factors,&mask);
        const float clear[4]{};context->ClearRenderTargetView(planeView_.Get(),clear);
        auto* rt=planeView_.Get();context->OMSetRenderTargets(1,&rt,nullptr);context->OMSetBlendState(noBlend_.Get(),clear,0xffffffff);
        context->Draw(4,0);
        UINT targetCount=0;for(UINT n=0;n<targets.size();++n)if(targets[n])targetCount=n+1;
        context->OMSetRenderTargets(targetCount,targets.data(),depth);context->OMSetBlendState(blend,factors,mask);
        for(auto* target:targets)if(target)target->Release();if(depth)depth->Release();if(blend)blend->Release();
        const auto name="layer-"+std::to_string(layers_++);
        if(!Queue(device,context,plane_.Get(),DXGI_FORMAT_R32G32B32A32_FLOAT,name))throw std::runtime_error("plane staging failed");
        std::ofstream meta(folder_/(name+".json"));meta.exceptions(std::ios::failbit|std::ios::badbit);
        meta<<"{\"owner\":"<<Quote(owner)<<",\"texture\":"<<Quote(texture)<<",\"premultiplied\":true,\"constantBytes\":"<<size<<"}\n";meta.close();
        std::ofstream cb(folder_/(name+".constants"),std::ios::binary);cb.exceptions(std::ios::failbit|std::ios::badbit);cb.write(static_cast<const char*>(constants),size);cb.close();
    } catch(const std::exception& e) {Reset();status_=std::string("failed: ")+e.what();}
    catch(...) {Reset();status_="failed: layer capture";}
}
}

#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <filesystem>
#include <string>
#include <vector>
#include <utility>
#include "SceneStudyPolicy.h"

namespace ovl {
// Explicitly armed developer study. Records one clean snapshot and up to two
// premultiplied RGBA shader planes. No appearance changes or shader ABI changes.
class SceneStudy {
public:
    void Poll(ID3D11DeviceContext*,bool diagnostics) noexcept;
    bool WantsScene() const noexcept {return armedFrame_ && !order_ && jobs_.empty();}
    bool WantsOrder() const noexcept {return armedFrame_ && order_ && jobs_.empty();}
    bool RecordingOrder() const noexcept {return order_ && armedFrame_ && !jobs_.empty();}
    bool RecordingInnerOrder() const noexcept {return inner_ && RecordingOrder();}
    bool WantsInnerMarker() const noexcept {return markerTrial_ && RecordingInnerOrder() && !(orderStages_&(1u<<2));}
    bool PaintInnerMarker(ID3D11DeviceContext*,ID3D11RenderTargetView*,unsigned branch) noexcept;
    void OrderStage(ID3D11DeviceContext*,ID3D11RenderTargetView*,unsigned stage,unsigned activeWidth=0,unsigned activeHeight=0,unsigned branch=0) noexcept;
    bool Begin(ID3D11Device*,ID3D11DeviceContext*,ID3D11Texture2D*,DXGI_FORMAT,bool,unsigned drawPoint=0) noexcept;
    void Layer(ID3D11Device*,ID3D11DeviceContext*,const std::string&,const std::string&,const void*,unsigned) noexcept;
    std::string TakeStatus() {return std::exchange(status_,{});}
    void End() noexcept {if(!order_ && !jobs_.empty())armedFrame_=false;}
    void Reset() noexcept;
private:
    friend struct SceneStudyTestAccess;
    using Texture=Microsoft::WRL::ComPtr<ID3D11Texture2D>;
    struct Job {Texture texture;std::filesystem::path path;unsigned width{},height{},format{},bpp{};};
    SceneStudyPolicy policy_;
    std::filesystem::path root_,folder_;
    std::vector<Job> jobs_;
    Texture plane_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> planeView_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> noBlend_;
    std::string owner_,status_;
    unsigned layers_{},width_{},height_{};
    unsigned long long pollAt_{},deadline_{};
    bool marker_{},armedFrame_{},order_{},inner_{},markerTrial_{},painted_{};
    unsigned entryWidth_{},entryHeight_{};
    unsigned orderStages_{};
    size_t bytes_{};
    bool Queue(ID3D11Device*,ID3D11DeviceContext*,ID3D11Texture2D*,DXGI_FORMAT,const std::string&);
};
}

#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstddef>

namespace ovl {
// One owned, mip-filtered, pre-artwork snapshot per draw pass. Separate from the
// lens/NV copy: later optical copies must not overwrite reflection input or
// recursively reflect the helmet. No staging/readback, render hook or t4 binding.
class MaterialScene {
public:
    void Reset() noexcept;
    void Invalidate() noexcept {valid=false;status="not-requested";}
    // Optional top-left active extent excludes unrendered upscaler padding
    // before mip generation. Zero/zero preserves full-target callers.
    bool Capture(ID3D11Device*,ID3D11DeviceContext*,ID3D11RenderTargetView*,std::size_t budget,
        unsigned activeWidth=0,unsigned activeHeight=0) noexcept;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    unsigned width{},height{};
    std::size_t bytes{};
    bool valid{},linear{};
    const char* status{"not-captured"};
private:
    DXGI_FORMAT _storage{DXGI_FORMAT_UNKNOWN},_view{DXGI_FORMAT_UNKNOWN};
};
} // namespace ovl

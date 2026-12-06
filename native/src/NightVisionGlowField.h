#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstddef>
#include <array>
#include <cstdint>

namespace ovl {
// Small, owner-local, GPU-only masked emission field. Mip 6 is two regional
// averages (2x1); no scene readback and no full-resolution intermediate.
class NightVisionGlowField {
public:
    static constexpr unsigned width=128,height=64,regionalMip=6;
    static constexpr std::size_t allocationBytes=87384;
    bool Ensure(ID3D11Device*,std::size_t budget,double now) noexcept;
    enum class SamplePoll { Idle, Pending, Ready, Failed };
    struct Sample { std::uint64_t revision{};std::array<std::array<float,4>,2> regions{}; };
    // Explicit development diagnostic only: one 16-byte copy per requested
    // revision, polled on later frames with DO_NOT_WAIT. Never flush or spin.
    bool QueueSample(ID3D11Device*,ID3D11DeviceContext*,std::size_t budget,std::uint64_t revision,double now) noexcept;
    SamplePoll PollSample(ID3D11DeviceContext*,double now,Sample&) noexcept;
    void ReleaseSample() noexcept;
    std::uint64_t SampleRevision() const noexcept { return _sampleRevision; }
    const char* sampleStatus{"not-requested"};
    void Reset() noexcept;
    void Invalidate() noexcept { valid=false; }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
    std::size_t bytes{};
    bool valid{};
    const char* status{"not-requested"};
private:
    double _retryAfter{},_sampleStarted{};
    std::uint64_t _sampleRevision{};
    bool _samplePending{};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> _sample;
};
// Independent optical bright-pass source. No irradiance compression or mips:
// threshold each scene sample before reduction, then blur this spatial image.
class NightVisionHaloField {
public:
    static constexpr unsigned width=512,height=256;
    static constexpr std::size_t allocationBytes=width*height*8;
    bool Ensure(ID3D11Device*,std::size_t budget,double now) noexcept;
    void Reset() noexcept;
    void Invalidate() noexcept { valid=false; }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
    std::size_t bytes{};
    bool valid{};
    const char* status{"not-requested"};
private:
    double _retryAfter{};
};
} // namespace ovl

#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <filesystem>
#include <cstdint>

namespace ovl {
// Opt-in, 180-second CPU-side trace. Renderer mutex serializes all access.
// No readback, GPU waits, hook relocation, or accepted layer-shader changes.
class VisibilityProbe {
public:
    bool Active() const { return _active; }
    bool Sampling() const { return _active && _sample; }
    void Begin(bool drawable, ID3D11DeviceContext* context);
    void Finish(ID3D11DeviceContext* context);
    void Stage(const char* name, ID3D11DeviceContext* context, bool force = false);
    void Present(bool drawable, ID3D11DeviceContext* context, ID3D11RenderTargetView* engineOutput);
    void Layer(ID3D11DeviceContext* context, int handle, const char* texture,
               const float* rect, float alpha);
    bool Marker(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
                unsigned width, unsigned height);
    void Reset();
    const char* outcome{"not-entered"};
    unsigned submitted{}, hidden{}, unready{}, badTexture{}, glassSkip{}, mapFailed{};
private:
#ifdef NATIVE_OVERLAYS_TESTS
    friend struct RendererTestAccess;
#endif
    void Poll(bool drawable);
    bool _active{}, _armed{}, _sample{}, _seenStamp{}, _markerFailed{}, _markerDrawn{};
    double _nextPoll{}, _until{}, _nextSample{}, _nextPresent{};
    std::uint64_t _ui{}, _present{}, _previousPresentUI{}, _sampleSerial{};
    std::filesystem::file_time_type _stamp{};
    Microsoft::WRL::ComPtr<ID3D11VertexShader> _vs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> _ps;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> _raster;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> _depth;
    Microsoft::WRL::ComPtr<ID3D11Device> _markerDevice;
};
}

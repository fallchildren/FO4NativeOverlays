#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>

namespace ovl
{
// Only state touched by the compositor. Also retains dynamic shader linkage,
// IA state and pixel UAVs; restoring shaders alone is not sufficient.
class PipelineState
{
	template <class T> struct Shader
	{
		Microsoft::WRL::ComPtr<T> object;
		std::array<ID3D11ClassInstance *, D3D11_SHADER_MAX_INTERFACES> classes{};
		UINT count = D3D11_SHADER_MAX_INTERFACES;
		~Shader()
		{
			for (auto *p : classes)
				if (p)
					p->Release();
		}
	};

  public:
	explicit PipelineState(ID3D11DeviceContext *c) : _c(c)
	{
		c->OMGetRenderTargets(8, _rtvs.data(), _dsv.GetAddressOf());
		Microsoft::WRL::ComPtr<ID3D11Device> device;
		c->GetDevice(&device);
		_uavCount = device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1 ? 64 : 8;
		c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, _uavCount, _uavs.data());
		c->RSGetViewports(&_viewportCount, _viewports.data());
		c->RSGetState(&_rs);
		c->OMGetDepthStencilState(&_depth, &_stencilRef);
		c->OMGetBlendState(&_blend, _factor, &_sampleMask);
		c->VSGetShader(&_vs.object, _vs.classes.data(), &_vs.count);
		c->PSGetShader(&_ps.object, _ps.classes.data(), &_ps.count);
		c->GSGetShader(&_gs.object, _gs.classes.data(), &_gs.count);
		c->HSGetShader(&_hs.object, _hs.classes.data(), &_hs.count);
		c->DSGetShader(&_ds.object, _ds.classes.data(), &_ds.count);
		c->PSGetShaderResources(0, UINT(_srvs.size()), _srvs.data());
		c->PSGetSamplers(0, 1, &_sampler);
		c->PSGetConstantBuffers(0, 1, _pscb[0].GetAddressOf());
		c->PSGetConstantBuffers(1, 1, _pscb[1].GetAddressOf());
		c->PSGetConstantBuffers(2, 1, _pscb[2].GetAddressOf());
		c->PSGetConstantBuffers(3, 1, _pscb[3].GetAddressOf());
		c->VSGetConstantBuffers(0, 1, &_vscb);
		c->IAGetInputLayout(&_layout);
		c->IAGetPrimitiveTopology(&_topology);
		c->IAGetIndexBuffer(&_index, &_indexFormat, &_indexOffset);
		c->IAGetVertexBuffers(0, 1, &_vertex, &_stride, &_vertexOffset);
	}
	PipelineState(const PipelineState &) = delete;
	PipelineState &operator=(const PipelineState &) = delete;
	~PipelineState()
	{
		Restore();
		for (auto *p : _rtvs)
			if (p)
				p->Release();
		for (auto *p : _srvs)
			if (p)
				p->Release();
		for (auto *p : _uavs)
			if (p)
				p->Release();
	}
	void Restore() noexcept
	{
		if (_restored)
			return;
		_restored = true;
		UINT rtCount = 8;
		while (rtCount && !_rtvs[rtCount - 1])
			--rtCount;
		std::array<UINT, 64> keep;
		keep.fill(~0u);
		UINT uavEnd = _uavCount;
		while (uavEnd > rtCount && !_uavs[uavEnd - 1])
			--uavEnd;
		if (uavEnd > rtCount)
			_c->OMSetRenderTargetsAndUnorderedAccessViews(rtCount, _rtvs.data(), _dsv.Get(), rtCount, uavEnd - rtCount,
														  _uavs.data() + rtCount, keep.data());
		else
			_c->OMSetRenderTargets(rtCount, _rtvs.data(), _dsv.Get());
		_c->OMSetBlendState(_blend.Get(), _factor, _sampleMask);
		_c->RSSetViewports(_viewportCount, _viewports.data());
		_c->RSSetState(_rs.Get());
		_c->OMSetDepthStencilState(_depth.Get(), _stencilRef);
		_c->VSSetShader(_vs.object.Get(), _vs.classes.data(), _vs.count);
		_c->PSSetShader(_ps.object.Get(), _ps.classes.data(), _ps.count);
		_c->GSSetShader(_gs.object.Get(), _gs.classes.data(), _gs.count);
		_c->HSSetShader(_hs.object.Get(), _hs.classes.data(), _hs.count);
		_c->DSSetShader(_ds.object.Get(), _ds.classes.data(), _ds.count);
		_c->PSSetShaderResources(0, UINT(_srvs.size()), _srvs.data());
		_c->PSSetSamplers(0, 1, _sampler.GetAddressOf());
		ID3D11Buffer* psBuffers[4]{ _pscb[0].Get(), _pscb[1].Get(), _pscb[2].Get(), _pscb[3].Get() };
		_c->PSSetConstantBuffers(0, 4, psBuffers);
		_c->VSSetConstantBuffers(0, 1, _vscb.GetAddressOf());
		_c->IASetInputLayout(_layout.Get());
		_c->IASetPrimitiveTopology(_topology);
		_c->IASetIndexBuffer(_index.Get(), _indexFormat, _indexOffset);
		_c->IASetVertexBuffers(0, 1, _vertex.GetAddressOf(), &_stride, &_vertexOffset);
	}

  private:
	ID3D11DeviceContext *_c;
	Shader<ID3D11VertexShader> _vs;
	Shader<ID3D11PixelShader> _ps;
	Shader<ID3D11GeometryShader> _gs;
	Shader<ID3D11HullShader> _hs;
	Shader<ID3D11DomainShader> _ds;
	std::array<ID3D11RenderTargetView *, 8> _rtvs{};
	std::array<ID3D11UnorderedAccessView *, 64> _uavs{};
	UINT _uavCount{};
	std::array<ID3D11ShaderResourceView *, 7> _srvs{}; // t0..t6, including outdoor sun visibility
	std::array<D3D11_VIEWPORT, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> _viewports{};
	UINT _viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilView> _dsv;
	Microsoft::WRL::ComPtr<ID3D11RasterizerState> _rs;
	Microsoft::WRL::ComPtr<ID3D11DepthStencilState> _depth;
	Microsoft::WRL::ComPtr<ID3D11BlendState> _blend;
	Microsoft::WRL::ComPtr<ID3D11SamplerState> _sampler;
	// Quad b0, engine lighting b1, evaluated night vision b2, NV emission b3.
	std::array<Microsoft::WRL::ComPtr<ID3D11Buffer>, 4> _pscb;
	Microsoft::WRL::ComPtr<ID3D11Buffer> _vscb, _index, _vertex;
	Microsoft::WRL::ComPtr<ID3D11InputLayout> _layout;
	D3D11_PRIMITIVE_TOPOLOGY _topology{};
	DXGI_FORMAT _indexFormat{};
	UINT _stencilRef{}, _sampleMask{}, _indexOffset{}, _stride{}, _vertexOffset{};
	FLOAT _factor[4]{};
	bool _restored{};
};
} // namespace ovl

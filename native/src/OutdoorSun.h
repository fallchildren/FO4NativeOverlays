#pragma once
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

namespace ovl {
struct EnvironmentLightingSample;
// Main compositor only. Returns this draw's visibility buffer, or nullptr to
// keep the existing sun response. The caller must restore PS t6 after drawing.
ID3D11ShaderResourceView* TakeOutdoorSunVisibility(ID3D11DeviceContext*,const EnvironmentLightingSample&,bool eligible) noexcept;
void ResetOutdoorSunVisibility() noexcept;
} // namespace ovl

// Access to the engine's swapchain, isolated in its own translation unit.
//
// Include order is a hard constraint in commonlibf4: REX/W32/BASE.h contains a
// #error if any Windows header is already in scope, so RE/Fallout.h must be
// included before <windows.h>/<d3d11.h>. Renderer.cpp needs both, so the
// engine-side lookup lives here behind a plain void* interface and the D3D code
// never has to include RE headers at all.

#pragma once
#include <cstdint>

namespace ovl
{
	// Returns the engine's current swapchain as an IDXGISwapChain*, or nullptr if
	// the renderer is not ready yet. Typed as void* specifically so this header
	// does not have to drag in dxgi.h.
	void* GetEngineSwapChain();

	// The engine's own render target view for the swapchain backbuffer, as void*.
	// Using this avoids calling IDXGISwapChain::GetBuffer altogether, which
	// returned E_NOINTERFACE under DXVK no matter which IID was passed.
	void* GetEngineBackBufferRTV();

	// Backbuffer size, filled from the engine window.
	bool GetEngineBackBufferSize(unsigned& width, unsigned& height);

	// The engine's Present function pointer, taken from the live swapchain's
	// vtable. nullptr if unavailable. This is
	// the only reliable source under Proton/DXVK.
	void* GetEnginePresent();

	// Render_UI consumes logical scene input 1, resolved through the live
	// allocation map on each call. Borrowed render-thread pointer; retain before
	// use. Null means skip, never fall back to an arbitrary bound data surface.
	void* GetEngineSceneColorRTV() noexcept;

	// Read-only, opt-in visibility diagnostic. Logical scene input 1 and
	// refraction data 14 are resolved through the engine's live allocation map,
	// NOT assumed to equal RendererData::renderTargets array indices.
	struct EngineTargetTrace {
		bool layoutVerified{}, available{}, imageSpaceEnabled{}, refractionActive{};
		unsigned scenePhysical{ ~0u }, refractionPhysical{ ~0u };
		void* sceneRTV{};
		void* refractionRTV{};
		std::uint64_t incomingLogicalLow{}, incomingLogicalHigh{};
	};
	EngineTargetTrace ReadEngineTargetTrace(void* incomingRTV) noexcept;

	// False while in menus or without a camera; identity detects state switches.
	bool GetEngineViewAngles(float& yaw, float& pitch, const void*& identity);

	// Current camera ID read directly at the render boundary, not a queued
	// movement sample or Papyrus event. -1 means unavailable/invalid.
	int GetEngineCameraState() noexcept;
}

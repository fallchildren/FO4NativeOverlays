#include "DrawPoint.h"

// CommonLib first: REX/W32 rejects being included after any Windows header.
#include "RE/Fallout.h"
#include "REX/LOG.h"

#include <MinHook.h>

#include <d3d11.h>

#include "Renderer.h"
#include "NightVisionEvaluation.h"
#include "BloodProbe.h"
#include "Settings.h"

namespace ovl
{
	namespace
	{
		// Candidate frame anchors.
		constexpr REL::ID kRenderPostUI{ 2318323 };
		constexpr REL::ID kRenderUI{ 2318322 };

		using VoidFn = void (*)();

		VoidFn g_origPostUI{ nullptr };
		VoidFn g_origRenderUI{ nullptr };

		bool g_installed{ false };
		bool g_probeDone{ false };
		bool g_inHook{ false };
		int  g_probeFrames{ 0 };

		// Identifies the render target the engine currently has bound. Used only
		// for the probe: it answers "do these two frame stages draw to the same
		// surface?", which is the question that decides the anchor.
		const void* BoundTarget(ID3D11DeviceContext* context)
		{
			if (!context) {
				return nullptr;
			}
			ID3D11RenderTargetView* rtv = nullptr;
			context->OMGetRenderTargets(1, &rtv, nullptr);
			if (rtv) {
				rtv->Release();
			}
			return rtv;
		}

		void ProbeFrameOrder(const char* stage, ID3D11DeviceContext* context)
		{
			if (!GetRuntimeSettings().diagnostics || g_probeDone || g_probeFrames >= 1) {
				return;
			}
			REX::INFO("[probe] {} bound target {:p}", stage, BoundTarget(context));
		}

		void TickNVProbe()
		{
			try { TickNightVisionEvaluationProbe(); }
			catch (...) {
				ResetNightVisionEvaluationProbe(false);
				REX::WARN("NV evaluation diagnostic failed; observation disabled, engine calls remain pass-through");
			}
		}

		void PostUIHook()
		{
			if (g_inHook) {
				return;
			}
			g_inHook = true;

			// Original first: this function performs the frame's upscale/
			// composite, so drawing before it would be replaced.
			g_origPostUI();
			if (!g_origRenderUI) TickNVProbe();

			auto* renderer = Renderer::GetSingleton();
			if (renderer) {
				renderer->ObserveVisibilityStage("post-ui-exit");
				if (!g_probeDone) {
					ProbeFrameOrder("Render_PostUI", renderer->Context());
				}
				// Only draw here if Render_UI is not available; otherwise the UI
				// hook owns the draw and drawing twice would double the overlay.
				if (!g_origRenderUI) {
					__try {
						renderer->DrawIntoCurrentTarget();
					} __except (EXCEPTION_EXECUTE_HANDLER) {
						REX::ERROR("exception in the Render_PostUI draw");
						renderer->DisableRendering();
					}
				}
			}

			g_inHook = false;
		}

		void RenderUIHook()
		{
			if (g_inHook) {
				return;
			}
			g_inHook = true;
			// Diagnostic polling/drain does not require a visible or ready lens.
			TickNVProbe();

			auto* renderer = Renderer::GetSingleton();

			// Draw BEFORE the UI pass: whatever the UI draws after this covers us,
			// which is exactly what we want for "HUD on top of overlay".
			if (renderer) {
				if (!g_probeDone) {
					ProbeFrameOrder("Render_UI (entry)", renderer->Context());
				}
				__try {
					renderer->DrawIntoCurrentTarget();
				} __except (EXCEPTION_EXECUTE_HANDLER) {
					REX::ERROR("exception in the Render_UI draw");
					renderer->DisableRendering();
				}
			}

			g_origRenderUI();
			if (renderer) renderer->ObserveVisibilityStage("ui-exit");

			if (renderer && !g_probeDone) {
				ProbeFrameOrder("Render_UI (exit)", renderer->Context());
				g_probeDone = true;
				if(GetRuntimeSettings().diagnostics) REX::INFO("[probe] frame-order probe complete");
			}

			g_inHook = false;
		}

		// Installs one candidate. Returns true if it hooked.
		bool InstallOne(const REL::ID& id, const char* name, VoidFn hook, VoidFn* original)
		{
			void* target = nullptr;
			__try {
				target = reinterpret_cast<void*>(id.address());
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				target = nullptr;
			}

			REX::INFO("{} id {} resolves to {:p}", name, id.id(), target);
			if (!target) {
				return false;
			}

			if (MH_CreateHook(target, reinterpret_cast<void*>(hook),
					reinterpret_cast<void**>(original)) != MH_OK) {
				REX::ERROR("MH_CreateHook({}) failed", name);
				return false;
			}
			if (MH_EnableHook(target) != MH_OK) {
				REX::ERROR("MH_EnableHook({}) failed", name);
				return false;
			}
			REX::INFO("{} hooked", name);
			return true;
		}
	}

	DrawPoint InstallBeforeUIHook()
	{
		if (g_installed) {
			return CurrentDrawPoint();
		}

		const MH_STATUS initStatus = MH_Initialize();
		if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED) {
			REX::ERROR("MH_Initialize failed (status {})", static_cast<int>(initStatus));
			return DrawPoint::Present;
		}

		// Render_UI is the UI pass itself, so drawing at its entry is the correct
		// place for "under the HUD". PostUI is installed as well purely for the
		// frame-order probe, which records whether both stages share a target.
		const bool haveUI = InstallOne(kRenderUI, "DrawWorld::Render_UI", &RenderUIHook, &g_origRenderUI);
		const bool havePost = InstallOne(kRenderPostUI, "DrawWorld::Render_PostUI", &PostUIHook, &g_origPostUI);

		g_installed = true;

		if (haveUI) {
			REX::INFO("drawing at Render_UI entry: the UI pass will cover the overlay");
			return DrawPoint::AfterUI;
		}
		if (havePost) {
			REX::WARN("Render_UI unavailable; drawing after Render_PostUI");
			return DrawPoint::BeforeUI;
		}
		return DrawPoint::Present;
	}

	DrawPoint CurrentDrawPoint()
	{
		if (!g_installed) {
			return DrawPoint::Present;
		}
		return g_origRenderUI ? DrawPoint::AfterUI
							  : (g_origPostUI ? DrawPoint::BeforeUI : DrawPoint::Present);
	}

	bool ProbeComplete()
	{
		return g_probeDone;
	}
}

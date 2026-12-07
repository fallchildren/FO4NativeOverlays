#include "DrawPoint.h"

// CommonLib first: REX/W32 rejects being included after any Windows header.
#include "RE/Fallout.h"
#include "REX/LOG.h"

#include <MinHook.h>

#include <d3d11.h>
#include <shlobj.h>
#include <intrin.h>
#include <cstring>
#include <filesystem>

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

		// Temporary 1.11.240 read-only study. These are existing engine calls
		// on the two Render_UI branches; no call-site writes and no extra draw.
		using ImageA=std::uintptr_t(*)(void*,unsigned,unsigned,unsigned,unsigned);
		using ImageB=std::uintptr_t(*)(unsigned,unsigned,unsigned);
		ImageA g_imageA{};
		ImageB g_imageB{};
		std::uintptr_t g_imageBase{};
		bool g_innerInstalled{},g_lateStockEnabled{};
		thread_local Renderer* g_innerStudy{};

		void SampleInner(unsigned branch) noexcept
		{
			__try {
				g_innerStudy->ObserveInnerOrder(branch);
				if(branch==1)g_innerStudy->DrawLateStockNV();
			}
			__except (EXCEPTION_EXECUTE_HANDLER) { REX::WARN("inner-order checkpoint failed"); }
		}

		std::uintptr_t ImageAObserver(void* self,unsigned a,unsigned b,unsigned c,unsigned d)
		{
			const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
			const auto result=g_imageA(self,a,b,c,d);
			if(g_innerStudy && caller==g_imageBase+0x21fa2bc)SampleInner(1);
			return result;
		}

		std::uintptr_t ImageBObserver(unsigned a,unsigned b,unsigned c)
		{
			const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
			const auto result=g_imageB(a,b,c);
			if(g_innerStudy && caller==g_imageBase+0x21fa2f5)SampleInner(2);
			return result;
		}

		bool InnerFingerprints(std::uintptr_t ui)
		{
			constexpr unsigned char a[]{0x48,0x89,0x5c,0x24,0x18,0x55,0x56,0x57,0x41,0x55};
			constexpr unsigned char b[]{0x48,0x83,0xec,0x38,0x44,0x8b,0xca,0x48,0xc7,0x44};
			constexpr unsigned char branch[]{0x80,0x3d,0x42,0xd4,0xd9,0x00,0x00};
			constexpr unsigned char callA[]{0xe8,0x64,0xb1,0xf8,0xff};
			constexpr unsigned char callB[]{0xe8,0xdb,0xbd,0xf8,0xff};
			__try {
				return g_imageBase && ui==g_imageBase+0x21fa200 &&
					!std::memcmp(reinterpret_cast<void*>(g_imageBase+0x2185420),a,sizeof(a)) &&
					!std::memcmp(reinterpret_cast<void*>(g_imageBase+0x21860d0),b,sizeof(b)) &&
					!std::memcmp(reinterpret_cast<void*>(g_imageBase+0x21fa247),branch,sizeof(branch)) &&
					!std::memcmp(reinterpret_cast<void*>(g_imageBase+0x21fa2b7),callA,sizeof(callA)) &&
					!std::memcmp(reinterpret_cast<void*>(g_imageBase+0x21fa2f0),callB,sizeof(callB));
			} __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
		}

		bool CanDeferStockNV() noexcept
		{
			if(!g_lateStockEnabled)return false;
			// The guarded CMP above chooses the image-space branch validated by the live marker.
			__try {return *reinterpret_cast<const volatile unsigned char*>(g_imageBase+0x2f97690)!=0;}
			__except(EXCEPTION_EXECUTE_HANDLER) {return false;}
		}

		void InstallInnerStudy(std::uintptr_t ui)
		{
			g_imageBase=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
			if(!InnerFingerprints(ui)) {REX::WARN("inner-order observer skipped: unexpected image-space layout");return;}
			auto* a=reinterpret_cast<void*>(g_imageBase+0x2185420);
			auto* b=reinterpret_cast<void*>(g_imageBase+0x21860d0);
			if(MH_CreateHook(a,reinterpret_cast<void*>(&ImageAObserver),reinterpret_cast<void**>(&g_imageA))!=MH_OK)return;
			if(MH_CreateHook(b,reinterpret_cast<void*>(&ImageBObserver),reinterpret_cast<void**>(&g_imageB))!=MH_OK) {MH_RemoveHook(a);return;}
			if(MH_EnableHook(a)!=MH_OK || MH_EnableHook(b)!=MH_OK) {MH_RemoveHook(a);MH_RemoveHook(b);return;}
			g_innerInstalled=true;g_lateStockEnabled=true;
			REX::INFO("stock NV visor output hooks installed (validated 1.11.240 signatures)");
		}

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
					renderer->DrawIntoCurrentTarget(CanDeferStockNV());
				} __except (EXCEPTION_EXECUTE_HANDLER) {
					REX::ERROR("exception in the Render_UI draw");
					renderer->DisableRendering();
				}
			}

			if(g_innerInstalled && renderer && renderer->HasInnerWork())g_innerStudy=renderer;
			__try { g_origRenderUI(); }
			__finally {
				g_innerStudy=nullptr;
				if(g_lateStockEnabled && renderer)renderer->FinishLateStockNV();
			}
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
		if(haveUI)InstallInnerStudy(kRenderUI.address());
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

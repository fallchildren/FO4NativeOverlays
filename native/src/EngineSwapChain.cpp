#include "EngineSwapChain.h"
#include "EngineTargetMapping.h"

// CommonLib FIRST, before any Windows header. See the header comment.
#include "RE/Fallout.h"
#include "REX/LOG.h"
#include <windows.h>
#include <cmath>

namespace ovl
{
	namespace
	{
		// IDXGISwapChain::Present
		constexpr int kPresentSlot = 8;
	}

	void* GetEngineSwapChain()
	{
		auto* window = RE::BSGraphics::GetCurrentRendererWindow();
		return window ? static_cast<void*>(window->swapChain) : nullptr;
	}

	void* GetEngineBackBufferRTV()
	{
		auto* window = RE::BSGraphics::GetCurrentRendererWindow();
		if (!window) {
			return nullptr;
		}
		return window->swapChainRenderTarget.rtView;
	}

	bool GetEngineBackBufferSize(unsigned& width, unsigned& height)
	{
		auto* window = RE::BSGraphics::GetCurrentRendererWindow();
		if (!window || window->windowWidth <= 0 || window->windowHeight <= 0) {
			return false;
		}
		width = static_cast<unsigned>(window->windowWidth);
		height = static_cast<unsigned>(window->windowHeight);
		return true;
	}

	int GetEngineCameraState() noexcept
	{
		static_assert(RE::CameraState::kFirstPerson==0 && RE::CameraState::k3rdPerson==8);
		__try {
			auto* camera=RE::PlayerCamera::GetSingleton();
			auto* state=camera?camera->currentState.get():nullptr;
			if(!state)return -1;
			const auto id=state->id.underlying();
			return id<RE::CameraStates::kTotal?static_cast<int>(id):-1;
		} __except(EXCEPTION_EXECUTE_HANDLER) {return -1;}
	}

	bool GetEngineViewAngles(float& yaw, float& pitch, const void*& identity)
	{
		auto* camera = RE::PlayerCamera::GetSingleton();
		auto* ui = RE::UI::GetSingleton();
		if (!camera || !ui || ui->menuMode != 0) return false;
		auto state = camera->GetCameraCurrentState();
		if (!state) return false;
		identity = state.get();
		RE::NiQuaternion q{};
		state->GetRotation(q);
		const float x = 2.0f * (q.x * q.y - q.w * q.z);
		const float y = 1.0f - 2.0f * (q.x * q.x + q.z * q.z);
		const float z = 2.0f * (q.y * q.z + q.w * q.x);
		yaw = std::atan2(x, y);
		pitch = std::atan2(z, std::sqrt(x*x + y*y));
		return std::isfinite(yaw) && std::isfinite(pitch);
	}

	namespace {
		bool TargetMapLayoutVerified()
		{
			// Exact read instruction in 1.11.240 SetCurrentRenderTarget. No
			// engine setters or rendering callbacks are invoked by this lookup.
			static REL::Relocation<const unsigned char*> setter{ REL::ID(2277188) };
			constexpr unsigned char mapRead[]{ 0x8b,0xb4,0x81,0xf4,0x0d,0x00,0x00 };
			return std::memcmp(setter.get()+0x72,mapRead,sizeof(mapRead))==0;
		}

		void* SceneColorUnchecked()
		{
			if(!TargetMapLayoutVerified())return nullptr;
			auto* data=RE::BSGraphics::GetRendererData();
			auto* manager=RE::BSGraphics::RenderTargetManager::GetSingleton();
			if(!data || !manager)return nullptr;
			const std::span<const std::byte> map{ reinterpret_cast<const std::byte*>(manager),
				kEngineTargetMapOffset+kEngineLogicalTargetCount*sizeof(std::uint32_t) };
			const auto physical=ReadEngineTargetIndex(map,1);
			return physical==kInvalidEngineTarget?nullptr:data->renderTargets[physical].rtView;
		}

		EngineTargetTrace ReadTargetTraceUnchecked(void* incomingRTV)
		{
			EngineTargetTrace out{};
			if(!TargetMapLayoutVerified())return out;
			out.layoutVerified=true;
			auto* data=RE::BSGraphics::GetRendererData();
			auto* manager=RE::BSGraphics::RenderTargetManager::GetSingleton();
			if (!data || !manager) return out;
			const std::span<const std::byte> map{ reinterpret_cast<const std::byte*>(manager),
				kEngineTargetMapOffset+kEngineLogicalTargetCount*sizeof(std::uint32_t) };
			out.scenePhysical=ReadEngineTargetIndex(map,1);
			out.refractionPhysical=ReadEngineTargetIndex(map,14);
			if(out.scenePhysical!=kInvalidEngineTarget)
				out.sceneRTV=data->renderTargets[out.scenePhysical].rtView;
			if(out.refractionPhysical!=kInvalidEngineTarget)
				out.refractionRTV=data->renderTargets[out.refractionPhysical].rtView;
			if(incomingRTV) for(unsigned logical=0;logical<kEngineLogicalTargetCount;++logical) {
				const auto physical=ReadEngineTargetIndex(map,logical);
				if(physical==kInvalidEngineTarget || data->renderTargets[physical].rtView!=incomingRTV) continue;
				if(logical<64)out.incomingLogicalLow|=std::uint64_t{1}<<logical;
				else out.incomingLogicalHigh|=std::uint64_t{1}<<(logical-64);
			}
			static REL::Relocation<const bool*> imagespace{ REL::ID(4784523) };
			static REL::Relocation<const bool*> refraction{ REL::ID(2713324) };
			out.imageSpaceEnabled=*imagespace;
			out.refractionActive=*refraction;
			out.available=true;
			return out;
		}
	}

	void* GetEngineSceneColorRTV() noexcept
	{
		__try { return SceneColorUnchecked(); }
		__except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
	}

	EngineTargetTrace ReadEngineTargetTrace(void* incomingRTV) noexcept
	{
		// A diagnostic lookup failure must not disable the accepted renderer.
		__try { return ReadTargetTraceUnchecked(incomingRTV); }
		__except (EXCEPTION_EXECUTE_HANDLER) { return {}; }
	}

	void* GetEnginePresent()
	{
		auto* chain = GetEngineSwapChain();
		if (!chain) {
			return nullptr;
		}

		void** vtable = *reinterpret_cast<void***>(chain);
		if (!vtable) {
			return nullptr;
		}
		return vtable[kPresentSlot];
	}
}

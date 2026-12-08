#include "EngineLighting.h"

#if defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
// Shipping material-only flavor: no native engine-light resolver, layout probes,
// borrowed pointers or engine-lock writes are compiled into this translation unit.
namespace ovl {
void EnableEngineLightingCapture(bool) noexcept {}
void ResetEngineLightingCapture() noexcept {}
void CaptureEngineLightingFrame() noexcept {}
EnvironmentLightingSample ReadEngineLightingFrame() { return {}; }
std::uint32_t EngineLightingFrameNumber() noexcept { return 0; }
bool EngineLightingLayoutVerified() noexcept { return false; }
const char* EngineLightingLayoutReason() noexcept { return "compiled-out-material-only"; }
}
#else
// CommonLib first: REX/W32 rejects being included after any Windows header.
#if !defined(NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS)
#include "F4SE/F4SE.h"
#include "RE/Fallout.h"
#include "REX/LOG.h"
#endif

#include <windows.h>
#if !defined(NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS)
#include <MinHook.h>
#endif
#include "ReadRegionCache.h"
#include "Settings.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>

namespace ovl
{
	namespace
	{
		std::mutex mutex;
		EnvironmentLightingSample latest;
		thread_local ReadRegionCache readRegions;
		thread_local bool capturing{};
		std::uint32_t frameCounter{};
		bool enabled{ false };
		bool layoutChecked{};
		bool layoutOk{};
		const char* layoutReason{ "unchecked" };

		double Now()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// Committed, readable, non-guard pages only. Defensive: this is not a
		// lifetime guarantee, and it is deliberately the only read primitive so
		// the portable fixtures exercise the same bounds policy.
		bool QueryReadable(const void* address, std::size_t size,MEMORY_BASIC_INFORMATION& info) noexcept
		{
			const auto start = reinterpret_cast<std::uintptr_t>(address);
			if (start < 0x10000 || size == 0 || start + size < start) return false;
			if(capturing)++readRegions.queries;
			if (VirtualQuery(address, &info, sizeof(info)) != sizeof(info)) return false;
			if (info.State != MEM_COMMIT || (info.Protect & PAGE_GUARD)) return false;
			const auto access = info.Protect & 0xff;
			if (access != PAGE_READONLY && access != PAGE_READWRITE && access != PAGE_WRITECOPY &&
				access != PAGE_EXECUTE_READ && access != PAGE_EXECUTE_READWRITE && access != PAGE_EXECUTE_WRITECOPY) return false;
			const auto regionEnd = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
			return start + size <= regionEnd;
		}

		bool Readable(const void* address,std::size_t size) noexcept {
			if(capturing)++readRegions.reads;
			const auto start=reinterpret_cast<std::uintptr_t>(address);
			if(start<0x10000||!size||start>UINTPTR_MAX-size)return false;
			if(readRegions.active&&readRegions.Contains(start,size)){++readRegions.hits;return true;}
			MEMORY_BASIC_INFORMATION info{};
			if(!QueryReadable(address,size,info))return false;
			if(readRegions.active)readRegions.Remember(reinterpret_cast<std::uintptr_t>(info.BaseAddress),info.RegionSize);
			return true;
		}

		__declspec(noinline) bool CopyGuarded(void* out,const void* source,std::size_t size) noexcept {
			// Cached permissions are not lifetime proof. A leaf read fault must
			// return false normally so C++ scene-lock cleanup is not bypassed.
			__try {
				auto* destination=static_cast<unsigned char*>(out);
				const auto* bytes=static_cast<const volatile unsigned char*>(source);
				for(std::size_t i=0;i<size;++i)destination[i]=bytes[i];
				return true;
			}
			__except(EXCEPTION_EXECUTE_HANDLER){return false;}
		}

		bool SafeRead(const void* base, std::size_t offset, void* value, std::size_t size) noexcept
		{
			const auto address = reinterpret_cast<std::uintptr_t>(base);
			if (!base || offset > UINTPTR_MAX - address) return false;
			const auto* source = reinterpret_cast<const void*>(address + offset);
			if (!Readable(source, size)) return false;
			return CopyGuarded(value,source,size);
		}

		bool Writable(const void* address,std::size_t size) noexcept
		{
			// Lock writes always receive a fresh OS validation, never cached rights.
			MEMORY_BASIC_INFORMATION info{};
			if(!QueryReadable(address,size,info))return false;
			const auto access=info.Protect & 0xff;
			return access==PAGE_READWRITE || access==PAGE_WRITECOPY ||
				access==PAGE_EXECUTE_READWRITE || access==PAGE_EXECUTE_WRITECOPY;
		}

		template <std::size_t N>
		bool Matches(const unsigned char* base, std::size_t offset, const unsigned char (&expected)[N])
		{
			return base && Readable(base+offset,N) && std::memcmp(base + offset, expected, N) == 0;
		}

		// Fingerprints cover the critical lock/list, source fields, camera and
		// directional-ambient consumer. They are not lifetime or phase proof.
		bool VerifyLayout(const char*& reason)
		{
#if defined(NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS)
			return TestEngineLayout(reason);
#else
			static REL::Relocation<const unsigned char*> queuedLights{ REL::ID(2317467) };
			static REL::Relocation<const unsigned char*> luminanceAtPoint{ REL::ID(2318428) };
			static REL::Relocation<const unsigned char*> sunUpdate{ REL::ID(2270734) };
			constexpr unsigned char lockStore[]{ 0x4c, 0x8d, 0xa9, 0xd0, 0x01, 0x00, 0x00 };
			constexpr unsigned char nonShadowList[]{ 0x4c, 0x8d, 0xb5, 0x58, 0x01, 0x00, 0x00 };
			constexpr unsigned char shadowList[]{ 0x4c, 0x8d, 0xb5, 0x70, 0x01, 0x00, 0x00 };
			constexpr unsigned char appCulled[]{ 0xf6, 0x83, 0x08, 0x01, 0x00, 0x00, 0x01 };
			constexpr unsigned char dimmerRead[]{ 0xf3, 0x0f, 0x10, 0x93, 0x44, 0x01, 0x00, 0x00 };
			constexpr unsigned char radiusRead[]{ 0xf3, 0x0f, 0x10, 0x9b, 0x38, 0x01, 0x00, 0x00 };
			constexpr unsigned char specularRead[]{ 0xf3, 0x0f, 0x10, 0x8b, 0x78, 0x01, 0x00, 0x00 };
			constexpr unsigned char shapeRead[]{ 0x8b, 0x87, 0x80, 0x01, 0x00, 0x00 };
			constexpr unsigned char directionCopy[]{ 0x8b, 0x43, 0x70, 0x89, 0x83, 0x70, 0x01, 0x00, 0x00 };
			constexpr unsigned char ownerBeforeRelease[]{0x45,0x89,0x65,0x00,0x0f,0xae,0xf0,0xf0,0x45,0x0f,0xb1,0x65,0x04};
			if (!Matches(queuedLights.get(), 0x13, lockStore) ||
				!Matches(queuedLights.get(), 0x8f, nonShadowList) ||
				!Matches(queuedLights.get(), 0xb1, shadowList) ||
				!Matches(queuedLights.get(),0x2c2,ownerBeforeRelease)) {
				reason = "shadow-scene-layout"; return false;
			}
			if (!Matches(luminanceAtPoint.get(), 0x36, appCulled) ||
				!Matches(luminanceAtPoint.get(), 0x52, dimmerRead) ||
				!Matches(luminanceAtPoint.get(), 0x63, radiusRead) ||
				!Matches(luminanceAtPoint.get(), 0x100, specularRead) ||
				!Matches(luminanceAtPoint.get(), 0x166, shapeRead)) {
				reason = "point-light-layout"; return false;
			}
			if (!Matches(sunUpdate.get(), 0xe, directionCopy)) { reason = "sun-layout"; return false; }
			// BSDFLightShader::SetupGeometry directly addresses State+0xc0;
			// resolve its RIP-relative LEA and require the relocated State base.
			static REL::Relocation<const unsigned char*> setup{ REL::ID(2319150) };
			static REL::Relocation<std::uintptr_t> state{ REL::ID(2712479) };
			constexpr unsigned char ambientLea[]{0x48,0x8d,0x15};
			if(!Matches(setup.get(),0x3c5,ambientLea) || !Readable(setup.get()+0x3c8,4)) {
				reason="ambient-consumer";return false;
			}
			std::int32_t displacement{};std::memcpy(&displacement,setup.get()+0x3c8,4);
			const auto ambient=reinterpret_cast<std::uintptr_t>(setup.get()+0x3cc)+displacement;
			if(ambient!=state.get()+0xc0) {reason="state-address";return false;}
			static REL::Relocation<const unsigned char*> camera{ REL::ID(2228956) };
			constexpr unsigned char cameraGetter[]{0x48,0x8b,0x80,0x40,0x01,0x00,0x00};
			if(!Matches(camera.get(),7,cameraGetter)) {reason="camera-getter";return false;}
			reason = "fingerprints-ok"; return true;
#endif
		}

		bool VerifyLayoutGuarded(const char*& reason) noexcept {
			__try {return VerifyLayout(reason);}
			__except(EXCEPTION_EXECUTE_HANDLER) {reason="layout-exception";return false;}
		}

		bool StatePlausible(const void* state, bool& interior,std::uint32_t& frame)
		{
			unsigned char inInterior{}, sceneGraph{};
			float nearPlane{}, farPlane{};
			if (!SafeRead(state, 0x40, &frame, 4) ||
				!SafeRead(state, 0x54, &inInterior, 1) || inInterior > 1 ||
				!SafeRead(state, 0xa9, &sceneGraph, 1) || sceneGraph > 4 ||
				!SafeRead(state, 0x160, &nearPlane, 4) || !std::isfinite(nearPlane) ||
				!SafeRead(state, 0x164, &farPlane, 4) || !std::isfinite(farPlane)) return false;
			if (!(nearPlane > 0.f) || !(farPlane > nearPlane) || farPlane > 1e7f) return false;
			interior = inInterior != 0;
			return true;
		}

		// Non-blocking equivalent of the engine's BSSpinLock: same word layout,
		// same unlock rule, but a failed acquire returns immediately. Never spins
		// and never calls an unverified engine lock function, so a lock that is
		// already held cannot deadlock the render thread.
		class TrySceneLightLock
		{
		public:
			explicit TrySceneLightLock(const void* node)
			{
				const auto base = reinterpret_cast<std::uintptr_t>(node);
				if (!node || base>UINTPTR_MAX-0x1d8 || (base & 3) ||
					!Writable(reinterpret_cast<const void*>(base+0x1d0),8)) return;
				_lock = reinterpret_cast<volatile LONG*>(base + 0x1d4);
				_owner = reinterpret_cast<volatile LONG*>(base + 0x1d0);
				if (InterlockedCompareExchange(_lock, 1, 0) == 0) {
					InterlockedExchange(_owner, static_cast<LONG>(GetCurrentThreadId()));
					_held = true;
				}
			}
			~TrySceneLightLock()
			{
				if (!_held) return;
				// Owner must be cleared BEFORE releasing count: a new owner may
				// acquire immediately when count becomes zero (.240 engine order).
				if (InterlockedCompareExchange(_lock, 1, 1) == 1) {
					InterlockedExchange(_owner, 0);
					InterlockedCompareExchange(_lock, 0, 1);
				} else InterlockedDecrement(_lock);
			}
			TrySceneLightLock(const TrySceneLightLock&) = delete;
			TrySceneLightLock& operator=(const TrySceneLightLock&) = delete;
			[[nodiscard]] bool Held() const noexcept { return _held; }
		private:
			volatile LONG* _lock{};
			volatile LONG* _owner{};
			bool _held{};
		};

#if !defined(NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS)
#include "RoomLighting.inl"
#endif

		EngineLightTypes ResolveTypes()
		{
#if defined(NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS)
			auto types=TestEngineLightTypes();
			BindEnvironmentState(SafeRead,types.state,types);
			return types;
#else
			EngineLightTypes types{};
			static REL::Relocation<std::uintptr_t> state{ REL::ID(2712479) };
			static REL::Relocation<std::uintptr_t> cameraVtable{ REL::ID(1305073) };
			static REL::Relocation<std::uintptr_t> sunVtable{ REL::ID(70374) };
			static REL::Relocation<std::uintptr_t> directionalVtable{ REL::ID(442823) };
			static REL::Relocation<std::uintptr_t> pointLightVtable{ REL::ID(496353) };
			static REL::Relocation<std::uintptr_t> niLightVtable{ REL::ID(383291) };
			static REL::Relocation<std::uintptr_t> bsLightVtable{ REL::ID(1277885) };
			static REL::Relocation<std::uintptr_t> sceneNodeVtable{ REL::ID(646535) };
			types.camera = reinterpret_cast<std::uintptr_t>(RE::Main::WorldRootCamera());
			types.cameraVtable = cameraVtable.get();
			types.sunNode = sunVtable.get();
			types.directional = directionalVtable.get();
			types.source = niLightVtable.get();
			types.sourcePoint = pointLightVtable.get();
			types.bsLight = bsLightVtable.get();
			types.sceneNode = sceneNodeVtable.get();
			types.sky=reinterpret_cast<std::uintptr_t>(RE::Sky::GetSingleton());
			BindEnvironmentState(SafeRead,state.get(),types);
			return types;
#endif
		}

		EnvironmentLightingSample CaptureLockedImpl(std::uint32_t frame);

		EnvironmentLightingSample CaptureGuarded(std::uint32_t frame) noexcept
		{
			// SEH stays in its own function: clang's MSVC SEH state calculation
			// crashed when this lived inside a larger task lambda/body.
			__try { return CaptureLockedImpl(frame); }
			__except (EXCEPTION_EXECUTE_HANDLER) {
				EnvironmentLightingSample failed{};
				failed.frame = frame;
				failed.timestamp = Now();
				failed.status = "exception";
				return failed;
			}
		}

		EnvironmentLightingSample CaptureUnchecked(std::uint32_t frame,EngineLightTypes& types)
		{
			EnvironmentLightingSample sample{};
			sample.frame = frame;
			sample.timestamp = Now();
#if defined(NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS)
			bool outdoors{};
			if(!TestEngineWorldContext(outdoors)) {sample.status="not-in-world";return sample;}
#else
			auto* ui = RE::UI::GetSingleton();
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* cell = player ? player->GetParentCell() : nullptr;
			auto* sky = RE::Sky::GetSingleton();
			if (!ui || ui->menuMode != 0 || !cell || !sky) { sample.status = "not-in-world"; return sample; }
			const bool outdoors = !cell->IsInterior() && sky->mode == RE::Sky::Mode::kFull;
#endif
			const bool verified = layoutChecked && layoutOk;
			if (!verified) {
				sample.status = layoutChecked ? layoutReason : "layout-unchecked";
				return sample;
			}

			types = ResolveTypes();
			bool interior{};std::uint32_t engineFrame{};
			if (!StatePlausible(reinterpret_cast<const void*>(types.state),interior,engineFrame)) {
				sample.status="state-layout";return sample;
			}
			if(interior != !outdoors) {sample.status="scene-mismatch";return sample;}
			sample=ReadEnvironmentFrame(SafeRead,types,frame,sample.timestamp,outdoors,true);
			sample.engineFrame=engineFrame;
			return sample;
		}

		// The light list is read only while holding the engine's own lock, and
		// only with a non-blocking acquire. A failed acquire keeps the ambient
		// and sun terms and reports no local lights for that frame.
		EnvironmentLightingSample CaptureLockedImpl(std::uint32_t frame)
		{
			EngineLightTypes types{};
			auto sample = CaptureUnchecked(frame,types);
			if (!sample.valid) return sample;
			const void* node=reinterpret_cast<const void*>(types.scene);
			std::uintptr_t vt{};
			if(!node)sample.status="no-scene";
			else if(!SafeRead(node,0,&vt,8) || vt!=types.sceneNode)sample.status="scene-vtable";
			else {
				TrySceneLightLock lock(node);
				if(!lock.Held())sample.status="lights-busy";
				else {
#if defined(NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS)
					TestEngineAfterLock();
					ReadEnvironmentLights(SafeRead,node,types,sample);
#else
					sample.sceneIdentity=types.scene;
					ReadEnvironmentLights(SafeRead,node,types,sample,CurrentLightingRoom(sample,types),roomBoxLayoutVerified);
#endif
					if(sample.localsValid)sample.status=sample.sunValid ? "active" : "ambient-locals";
				}
			}
			// Prove the CPU read did not straddle an engine frame or scene switch.
			// This still does not certify the UI-entry lighting phase.
			std::uint32_t currentFrame{};std::uintptr_t currentScene{};
			if(!SafeRead(reinterpret_cast<void*>(types.state),0x40,&currentFrame,4) ||
				!SafeRead(reinterpret_cast<void*>(types.state),0,&currentScene,8) ||
				currentFrame!=sample.engineFrame || currentScene!=types.scene) {
				sample={};sample.frame=frame;sample.timestamp=Now();sample.status="frame-scene-changed";
			} else sample.sceneIdentity=currentScene;
			return sample;
		}
	}

	void EnableEngineLightingCapture(bool value) noexcept
	{
		std::scoped_lock lock(mutex);
		if (value == enabled && (!value || layoutChecked)) return;
		enabled = value;
		latest = {};
		if (value) {
			const char* reason = "unchecked";
			layoutChecked = true;
			layoutOk = VerifyLayoutGuarded(reason);
			layoutReason = reason;
#if !defined(NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS)
			REX::INFO("engine lighting capture {} (layout {})", layoutOk ? "enabled" : "rejected", layoutReason);
			if(layoutOk) {
				static std::once_flag roomLightingStartup;
				std::call_once(roomLightingStartup,[] { try {InstallRoomLightingObserver();} catch(...) {} });
			}
#endif
		} else {
#if !defined(NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS)
			REX::INFO("engine lighting capture disabled");
#endif
		}
	}

	void ResetEngineLightingCapture() noexcept
	{
		std::scoped_lock lock(mutex);
		latest = {};
		enabled = false;
		frameCounter = 0;
		layoutChecked = false;
		layoutOk = false;
		layoutReason = "unchecked";
	}

	void CaptureEngineLightingFrame() noexcept
	{
		// Serialize capture/reset/enable; no old-generation sample may publish
		// after reset, and layout flags cannot race the reader.
		std::scoped_lock lock(mutex);
		if(!enabled)return;
#if defined(NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS)
		readRegions.Reset(true);
#else
		readRegions.Reset(GetRuntimeSettings().lightingReadCache);
#endif
		capturing=true;
		latest=CaptureGuarded(++frameCounter);
		latest.validationReads=readRegions.reads;latest.validationQueries=readRegions.queries;latest.validationHits=readRegions.hits;
		capturing=false;readRegions.Reset(false);
	}

	EnvironmentLightingSample ReadEngineLightingFrame()
	{
		std::scoped_lock lock(mutex);
		return latest;
	}

	std::uint32_t EngineLightingFrameNumber() noexcept
	{
		std::scoped_lock lock(mutex);
		return frameCounter;
	}

	bool EngineLightingLayoutVerified() noexcept
	{
		std::scoped_lock lock(mutex);
		return layoutOk;
	}

	const char* EngineLightingLayoutReason() noexcept
	{
		std::scoped_lock lock(mutex);
		return layoutReason;
	}
}
#endif // NATIVE_OVERLAYS_MATERIAL_ONLY

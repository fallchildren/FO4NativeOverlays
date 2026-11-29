#include "MovementInputs.h"
#include "SunLightReader.h"
#include "Settings.h"
#include "F4SE/F4SE.h"
#include "RE/Fallout.h"
#include "REX/LOG.h"
#include <windows.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>

namespace ovl
{
	namespace
	{
		std::mutex mutex;
		MovementSample sample;
		EnvironmentLightSample environmentSample;
		SunLightSample sunLightSample;
		LightCameraSample lightCameraSample;
		WeatherSample weatherSample;
		VisibilityViewSample visibilityViewSample;
		std::atomic<bool> queued{ false }, environmentQueued{ false }, weatherQueued{ false }, visibilityQueued{ false }, sunQueued{ false }, lightCameraQueued{ false };
		double nextVisibilityRequest{};
		std::atomic<unsigned> generation{ 0 };
		bool enabled{ false };
		double readyAt{}, nextRequest{}, nextProbe{}, nextEnvironmentRequest{}, nextWeatherRequest{}, nextSunRequest{}, nextLightCameraRequest{};
		double Now()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}
	}

	void ResetMovementInputs(bool active)
	{
		std::scoped_lock lock(mutex);
		++generation;
		enabled = active;
		readyAt = Now() + 2.0;
		nextRequest = nextEnvironmentRequest = nextWeatherRequest = nextSunRequest = nextLightCameraRequest = readyAt;
		sample = {};
		environmentSample = {};
		sunLightSample = {};
		lightCameraSample = {};
		weatherSample = {};
		visibilityViewSample = {};
		nextVisibilityRequest = readyAt;
	}

	VisibilityViewSample ReadVisibilityViewSample()
	{
		std::scoped_lock lock(mutex);
		auto result=visibilityViewSample;
		const double age=Now()-result.timestamp;
		result.valid=result.valid && enabled && age>=0 && age<=1;
		return result;
	}

	void RequestVisibilityViewSample()
	{
		unsigned requestedGeneration;
		{
			std::scoped_lock lock(mutex);
			if(!enabled || Now()<nextVisibilityRequest)return;
			nextVisibilityRequest=Now()+.25;requestedGeneration=generation.load();
		}
		if(visibilityQueued.exchange(true))return;
		auto* tasks=F4SE::GetTaskInterface();
		if(!tasks){visibilityQueued=false;return;}
		tasks->AddTask([requestedGeneration] {
			VisibilityViewSample result;
			if(requestedGeneration==generation.load()) {
				auto* player=RE::PlayerCharacter::GetSingleton();
				auto* ui=RE::UI::GetSingleton();
				auto* calendar=RE::Calendar::GetSingleton();
				auto* sky=RE::Sky::GetSingleton();
				if(player && ui && calendar && calendar->gameHour) {
					auto position=player->GetPosition();
					auto* camera=RE::PlayerCamera::GetSingleton();
					if(camera)camera->GetCameraPosition(position,true);
					result.hour=calendar->gameHour->value;
					result.x=position.x;result.y=position.y;result.z=position.z;
					// Player orientation is diagnostic context, not an exact camera matrix.
					result.yaw=player->data.angle.z;result.pitch=player->data.angle.x;
					if(auto* cell=player->GetParentCell())result.cell=cell->GetFormID();
					if(sky && sky->currentWeather)result.weather=sky->currentWeather->GetFormID();
					result.menu=ui->menuMode;result.timestamp=Now();
					result.valid=std::isfinite(result.hour)&&std::isfinite(result.yaw)&&std::isfinite(result.pitch)&&
						std::isfinite(result.x)&&std::isfinite(result.y)&&std::isfinite(result.z);
				}
			}
			{std::scoped_lock lock(mutex);if(requestedGeneration==generation.load())visibilityViewSample=result;}
			visibilityQueued=false;
		});
	}

	MovementSample ReadMovementSample()
	{
		std::scoped_lock lock(mutex);
		auto result = sample;
		if (!enabled || !result.Fresh(Now())) result.valid = false;
		return result;
	}

	void RequestMovementSample()
	{
		unsigned requestedGeneration;
		{
			std::scoped_lock lock(mutex);
			if (!enabled || Now() < nextRequest) return;
			nextRequest = Now() + 0.05;
			requestedGeneration = generation.load();
		}
		if (queued.exchange(true)) return;
		auto* tasks = F4SE::GetTaskInterface();
		if (!tasks) { queued = false; return; }
		tasks->AddTask([requestedGeneration]() {
			// Snapshot only; never take a renderer lock from this task.
			MovementSample result;
			if (requestedGeneration == generation.load()) {
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* ui = RE::UI::GetSingleton();
				if (player && ui && ui->menuMode == 0) {
					RE::NiPoint3 velocity{};
					player->GetLinearVelocity(velocity);
					const float yaw = player->data.angle.z;
					result.yaw = yaw;
					const float s = std::sin(yaw), c = std::cos(yaw);
					result.right = velocity.x * c - velocity.y * s;
					result.forward = velocity.x * s + velocity.y * c;
					result.vertical = velocity.z;
					result.sprinting = player->DoGetSprinting();
					result.grounded = player->DoGetCharacterState() == RE::IMovementState::CHARACTER_STATE::kOnGround;
					result.valid = std::isfinite(result.right) && std::isfinite(result.forward) && std::isfinite(result.vertical);
					result.timestamp = Now();
				}
			}
			{
				std::scoped_lock lock(mutex);
				if (requestedGeneration == generation.load()) sample = result;
			}
			queued = false;
		});
	}

	EnvironmentLightSample ReadEnvironmentLightSample()
	{
		std::scoped_lock lock(mutex);
		auto result = environmentSample;
		result.valid = enabled && result.Fresh(Now());
		return result;
	}

	void RequestEnvironmentLightSample()
	{
		unsigned requestedGeneration;
		{
			std::scoped_lock lock(mutex);
			if (!enabled || Now() < nextEnvironmentRequest) return;
			nextEnvironmentRequest = Now() + .25;
			requestedGeneration = generation.load();
		}
		if (environmentQueued.exchange(true)) return;
		auto* tasks = F4SE::GetTaskInterface();
		if (!tasks) { environmentQueued = false; return; }
		tasks->AddTask([requestedGeneration]() {
			EnvironmentLightSample result;
			if (requestedGeneration == generation.load()) {
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* ui = RE::UI::GetSingleton();
				if (player && ui && ui->menuMode == 0 && player->currentProcess) {
					result.level = player->currentProcess->GetActorLightLevel();
					result.timestamp = Now();
					result.valid = std::isfinite(result.level) && result.level >= 0;
				}
			}
			{
				std::scoped_lock lock(mutex);
				if (requestedGeneration == generation.load()) environmentSample = result;
			}
			environmentQueued = false;
		});
	}

	SunLightSample ReadSunLightSample()
	{
		std::scoped_lock lock(mutex);
		auto result = sunLightSample;
		result.valid = enabled && result.Fresh(Now());
		return result;
	}

	namespace {
		// VirtualQuery keeps this read-only probe out of a per-candidate SEH frame
		// (clang's MSVC SEH support crashed on that helper); the whole task still
		// has an outer exception guard. Committed, non-guard pages only.
		bool Readable(const void* address, std::size_t size) noexcept
		{
			const auto start = reinterpret_cast<std::uintptr_t>(address);
			if (start < 0x10000 || size == 0 || start + size < start) return false;
			MEMORY_BASIC_INFORMATION info{};
			if (VirtualQuery(address, &info, sizeof(info)) != sizeof(info)) return false;
			if (info.State != MEM_COMMIT || (info.Protect & PAGE_GUARD)) return false;
			const auto access = info.Protect & 0xff;
			if (access != PAGE_READONLY && access != PAGE_READWRITE && access != PAGE_WRITECOPY &&
				access != PAGE_EXECUTE_READ && access != PAGE_EXECUTE_READWRITE && access != PAGE_EXECUTE_WRITECOPY) return false;
			const auto regionEnd = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
			return start + size <= regionEnd;
		}

		bool SafeRead(const void* base, std::size_t offset, void* value, std::size_t size) noexcept
		{
			const auto address = reinterpret_cast<std::uintptr_t>(base);
			if (offset > UINTPTR_MAX - address) return false;
			const auto* source = reinterpret_cast<const void*>(address + offset);
			if (!Readable(source, size)) return false;
			std::memcpy(value, source, size);
			return true;
		}

		bool SunLayoutVerified()
		{
			// Binary-verified role assignments in 1.11.240 Sun initialization.
			// Cloud and main light have the SAME type; do not search by type alone.
			static REL::Relocation<const unsigned char*> initialize{ REL::ID(2208952) };
			constexpr unsigned char mainStore[]{ 0x48,0x89,0x43,0x38 };
			constexpr unsigned char cloudStore[]{ 0x48,0x89,0x43,0x40 };
			constexpr unsigned char nodeStore[]{ 0x4c,0x89,0x73,0x10 };
			static REL::Relocation<const unsigned char*> update{ REL::ID(2270734) };
			constexpr unsigned char directionCopy[]{ 0x8b,0x43,0x70,0x89,0x83,0x70,0x01,0x00,0x00 };
			return std::memcmp(update.get()+0xe,directionCopy,sizeof(directionCopy))==0 && std::memcmp(initialize.get()+0x76f,mainStore,sizeof(mainStore))==0 &&
				std::memcmp(initialize.get()+0x846,cloudStore,sizeof(cloudStore))==0 &&
				std::memcmp(initialize.get()+0x4cf,nodeStore,sizeof(nodeStore))==0;
		}

		// Snapshot only. The singleton getter is the only engine call; no engine
		// setter or rendering callback is invoked. The portable core is tested
		// against synthetic memory independently of this Windows/engine wrapper.
		LightCameraSample ReadLightCameraUnchecked()
		{
			auto* ui=RE::UI::GetSingleton();
			auto* player=RE::PlayerCharacter::GetSingleton();
			auto* cell=player ? player->GetParentCell() : nullptr;
			if(!ui || ui->menuMode!=0 || !cell) return {};
			// Main::WorldRootCamera is a read-only getter, independently traced.
			// Projection uses world row0 for depth/W and row2/row1 for screen X/Y.
			static REL::Relocation<const unsigned char*> getter{ REL::ID(2228956) };
			static REL::Relocation<const unsigned char*> project{ REL::ID(2270345) };
			constexpr unsigned char cameraField[]{0x48,0x8b,0x80,0x40,0x01,0x00,0x00};
			constexpr unsigned char depthRow[]{0xf3,0x0f,0x11,0xb1,0x50,0x01,0x00,0x00};
			const bool layout=std::memcmp(getter.get()+7,cameraField,sizeof(cameraField))==0 &&
				std::memcmp(project.get()+0x2f2,depthRow,sizeof(depthRow))==0;
			if(!layout)return {};
			static REL::Relocation<std::uintptr_t> cameraVtable{ REL::ID(1305073) };
			auto* sky=RE::Sky::GetSingleton();
			const bool outdoors=!cell->IsInterior() && sky && sky->mode==RE::Sky::Mode::kFull;
			return ReadLightCameraMemory(SafeRead,RE::Main::WorldRootCamera(),cameraVtable.get(),Now(),outdoors,layout);
		}

		SunLightSample ReadSunLightUnchecked()
		{
			const bool layout = SunLayoutVerified();
			if (!layout) { SunLightSample out{}; out.status=SunReadStatus::LayoutMismatch; out.timestamp=Now(); return out; }
			static REL::Relocation<std::uintptr_t> sunVtable{ REL::ID(70374) };
			static REL::Relocation<std::uintptr_t> lightVtable{ REL::ID(442823) };
			static REL::Relocation<std::uintptr_t> billboard{ REL::ID(1145603) };
			return ReadSunLightMemory(SafeRead,RE::Sky::GetSingleton(),
				SunVtables{sunVtable.get(),lightVtable.get(),billboard.get()},Now(),layout);
		}
	}

	SunLightSample ReadSunLightGuarded() noexcept
	{
		__try { return ReadSunLightUnchecked(); }
		__except (EXCEPTION_EXECUTE_HANDLER) { return {}; }
	}

	LightCameraSample ReadLightCameraGuarded() noexcept
	{
		__try { return ReadLightCameraUnchecked(); }
		__except (EXCEPTION_EXECUTE_HANDLER) { return {}; }
	}

	LightCameraSample ReadLightCameraSample()
	{
		std::scoped_lock lock(mutex);
		auto result=lightCameraSample;result.valid=enabled && result.Fresh(Now());return result;
	}

	void RequestLightCameraSample()
	{
		unsigned requestedGeneration;
		{std::scoped_lock lock(mutex);if(!enabled || Now()<nextLightCameraRequest)return;
			nextLightCameraRequest=Now()+.05;requestedGeneration=generation.load();}
		if(lightCameraQueued.exchange(true))return;
		auto* tasks=F4SE::GetTaskInterface();
		if(!tasks){lightCameraQueued=false;return;}
		tasks->AddTask([requestedGeneration] {
			LightCameraSample result;
			if(requestedGeneration==generation.load())result=ReadLightCameraGuarded();
			{std::scoped_lock lock(mutex);if(requestedGeneration==generation.load())lightCameraSample=result;}
			lightCameraQueued=false;
		});
	}

	void RequestSunLightSample()
	{
		unsigned requestedGeneration;
		{
			std::scoped_lock lock(mutex);
			if(!enabled || Now()<nextSunRequest) return;
			nextSunRequest=Now()+.25;requestedGeneration=generation.load();
		}
		if(sunQueued.exchange(true)) return;
		auto* tasks=F4SE::GetTaskInterface();
		if(!tasks){sunQueued=false;return;}
		tasks->AddTask([requestedGeneration] {
			SunLightSample result;
			if(requestedGeneration==generation.load()) result=ReadSunLightGuarded();
			{std::scoped_lock lock(mutex);if(requestedGeneration==generation.load())sunLightSample=result;}
			sunQueued=false;
		});
	}

	WeatherSample ReadWeatherSample()
	{
		std::scoped_lock lock(mutex);
		auto result=weatherSample;result.valid=enabled && result.Fresh(Now());return result;
	}

		float SampleCover(RE::PlayerCharacter* player, RE::TESObjectCELL* cell)
		{
			if (!player || !cell) return 0;
			RE::NiPoint3 origin{};
			auto* camera = RE::PlayerCamera::GetSingleton();
			if (!camera || !camera->GetCameraPosition(origin, true)) {
				origin = player->GetPosition();
				origin.z += 150.0f;
			} else {
				origin.z += 30.0f; // clear the camera/head without starting above a low awning
			}
			static constexpr float offsets[5][2]{{0,0},{50,0},{-50,0},{0,50},{0,-50}};
			int hits=0;
			for (const auto& offset : offsets) {
				RE::NiPoint3 start{origin.x+offset[0],origin.y+offset[1],origin.z};
				RE::NiPoint3 end{start.x,start.y,start.z+1200.0f};
				RE::bhkPickData pick;
				pick.SetStartEnd(start,end);
				cell->Pick(pick);
				if (pick.HasHit()) ++hits;
			}
			return float(hits)/5.0f;
		}

		void RequestWeatherSample()
	{
		unsigned requestedGeneration;
		{
			std::scoped_lock lock(mutex);
			if(!enabled || Now()<readyAt || Now()<nextWeatherRequest) return;
			nextWeatherRequest=Now()+.25;requestedGeneration=generation.load();
		}
		if(weatherQueued.exchange(true)) return;
		auto* tasks=F4SE::GetTaskInterface();
		if(!tasks) {weatherQueued=false;return;}
		tasks->AddTask([requestedGeneration] {
			WeatherSample previous;
			{std::scoped_lock lock(mutex);previous=weatherSample;}
			WeatherSample result;
			if(requestedGeneration==generation.load()) {
				auto* player=RE::PlayerCharacter::GetSingleton();auto* ui=RE::UI::GetSingleton();
				auto* sky=RE::Sky::GetSingleton();
				auto* cell=player ? player->GetParentCell() : nullptr;
				if(player && ui && ui->menuMode==0 && sky && cell && sky->currentWeather && std::isfinite(sky->currentWeatherPct)) {
					auto rainy=[](const RE::TESWeather* weather) {
						if(!weather) return false;
						const auto flags=static_cast<unsigned char>(weather->weatherData[static_cast<int>(RE::TESWeather::WeatherData::kFlags)]);
						return (flags & static_cast<unsigned>(RE::TESWeather::WeatherDataFlags::kRainy)) &&
							!(flags & static_cast<unsigned>(RE::TESWeather::WeatherDataFlags::kSnow));
					};
					result.rain=WeatherRainAmount(rainy(sky->lastWeather),rainy(sky->currentWeather),sky->lastWeather ? sky->currentWeatherPct : 1.f);
					result.outdoors=!cell->IsInterior() && sky->mode==RE::Sky::Mode::kFull;
					if(result.outdoors && result.rain>.01f) {
						const float raw=SampleCover(player,cell);
						const double now=Now();
						if(previous.valid && previous.timestamp>0 && now>previous.timestamp && now-previous.timestamp<2.0)
							result.cover=previous.cover+(raw-previous.cover)*(1.f-std::exp(-float(now-previous.timestamp)/.35f));
						else
							result.cover=raw;
					}
					result.cover=std::clamp(result.cover,0.f,1.f);
					result.valid=true;result.timestamp=Now();
				}
			}
			{
				std::scoped_lock lock(mutex);
				if(requestedGeneration==generation.load()) weatherSample=result;
			}
			if(GetRuntimeSettings().diagnostics && result.valid && (!previous.valid || (previous.cover<.5f)!=(result.cover<.5f)))
				REX::INFO("weather cover: {:.2f} ({} above camera; smoothed diagnostic)",result.cover,result.cover<.5f?"open":"covered");
			weatherQueued=false;
		});
	}

	bool ProbeEnvironmentLight()
	{
		unsigned requestedGeneration;
		{
			std::scoped_lock lock(mutex);
			if (!enabled || Now() < readyAt || Now() < nextProbe) return false;
			nextProbe = Now() + 0.25;
			requestedGeneration = generation.load();
		}
		auto* tasks = F4SE::GetTaskInterface();
		if (!tasks) return false;
		tasks->AddTask([requestedGeneration]() {
			if (requestedGeneration != generation.load()) return;
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* ui = RE::UI::GetSingleton();
			if (!player || !ui || ui->menuMode != 0 || !player->currentProcess) return;
			const float level = player->currentProcess->GetActorLightLevel();
			{
				std::scoped_lock lock(mutex);
				if (requestedGeneration == generation.load())
					environmentSample = {level,Now(),std::isfinite(level) && level >= 0};
			}
			if(GetRuntimeSettings().diagnostics)
				REX::INFO("light probe: actor light level={} finite={} (raw, not calibrated)", level, std::isfinite(level));
		});
		return true;
	}

	bool ProbeAnimationVariable(const std::string& name)
	{
		if (name.empty() || name.size() > 128) return false;
		unsigned requestedGeneration;
		{
			std::scoped_lock lock(mutex);
			if (!enabled || Now() < readyAt || Now() < nextProbe) return false;
			nextProbe = Now() + 0.25;
			requestedGeneration = generation.load();
		}
		auto* tasks = F4SE::GetTaskInterface();
		if (!tasks) return false;
		tasks->AddTask([name, requestedGeneration]() {
			if (requestedGeneration != generation.load()) return;
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* ui = RE::UI::GetSingleton();
			if (!player || !ui || ui->menuMode != 0) return;
			RE::BSFixedString key{ name };
			float f = 0; bool b = false; std::int32_t i = 0;
			const bool hasFloat = player->GetGraphVariableImplFloat(key, f);
			const bool hasBool = player->GetGraphVariableImplBool(key, b);
			const bool hasInt = player->GetGraphVariableImplInt(key, i);
			REX::INFO("animation probe '{}': float={} ({}) bool={} ({}) int={} ({})",
				name, hasFloat, f, hasBool, b, hasInt, i);
		});
		return true;
	}
}

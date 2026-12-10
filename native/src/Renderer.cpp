// Include order matters here and is not negotiable:
//   1. our own header
//   2. CommonLib (RE/Fallout.h) - it asserts that no Windows headers are in
//      scope yet
//   3. Windows/D3D headers
//   4. the C++ standard library
#include "Renderer.h"
#include "OutdoorSun.h"
#include "RenderExtent.h"
#include "BloodFlow.h"
#include "BloodProbe.h"

// No RE/* headers here: they must be included before any Windows header, which
// Renderer.h already needs. Engine access is behind EngineSwapChain.h instead.
#include "DrawPoint.h"
#include "Effects.h"
#include "Layout.h"
#include "Material.h"
#include "NightVision.h"
#include "NightVisionEvaluation.h"
#include "ShaderConstants.h"
#include "Settings.h"
#include "PipelineState.h"
#include "EngineSwapChain.h"
#include "CameraVisibility.h"
#include "EngineState.h"
#include "REX/LOG.h"

#include "DDSTextureLoader11.h"

#include <MinHook.h>

#include <windows.h>

#include <fstream>
#include <limits>

namespace ovl
{
	namespace
	{
		// IDXGISwapChain::Present. A vtable slot, so it is stable across game
		// versions; keep native guarded access at this boundary.
		constexpr int kPresentSlot = 8;
		static_assert(MaterialChannelLayout(DXGI_FORMAT_BC5_UNORM)==1);
		static_assert(MaterialChannelLayout(DXGI_FORMAT_R8G8B8A8_UNORM)==3);
		static_assert(MaterialChannelLayout(DXGI_FORMAT_R16G16_UNORM)==1);

		using PresentFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);

		bool CameraAllows(const RenderOverlay& overlay) noexcept {
			return CameraPolicyAllows(overlay.definition.when.firstPerson,
				overlay.definition.when.thirdPerson,GetEngineCameraState());
		}

		// Declarative gate: the authored trigger decides, engine state answers.
		// Legacy definitions without a `trigger` block keep the previous policy.
		// The menu mask is passed in because it costs one engine lookup per known
		// menu and must be sampled once per frame, not once per overlay.
		bool InstanceAllows(const RenderOverlay& overlay, unsigned openMenus) noexcept {
			const auto& when = overlay.definition.when;
			if (!when.hasTrigger) return CameraAllows(overlay);
			if (overlay.intentHidden) return false;
			EngineState state;
			state.firstPerson = GetEngineCameraState() == 0;
			state.wornSatisfied = overlay.wornSatisfied;
			state.openMenus = openMenus;
			return when.trigger.Evaluate(state);
		}

		// Both cameras authored means "never fade on a camera change", exactly as
		// the 2.x policy behaved.
		bool Unrestricted(const RenderOverlay& overlay) noexcept {
			const auto& when = overlay.definition.when;
			if (when.hasTrigger) return when.trigger.showCamera == kAnyCamera;
			return when.firstPerson && when.thirdPerson;
		}

		// Fade-in only: hiding is deliberately immediate (see
		// CameraVisibilityTransition::Observe), so an authored `fade.out` cannot
		// shorten or lengthen anything yet and is accepted as reserved syntax.
		float CameraFadeInSeconds(const RenderOverlay& overlay) noexcept {
			const auto& when = overlay.definition.when;
			if (when.hasTrigger && when.trigger.fadeIn > 0.f) return when.trigger.fadeIn;
			return 0.2f;
		}

		// Bounded, allocation-light diagnostic line for the observe-only NV probe.
		std::string DescribeNightVision(const NightVisionProbeSample& sample)
		{
			char line[256]{};
			std::snprintf(line, sizeof(line), "status=%s nodes=%u shown=%u rejected=%u layout=%s inst=",
				sample.status, sample.nodes, sample.count, sample.rejected,
				NightVisionLayoutReason());
			std::string out{ line };
			for (std::uint32_t i = 0; i < sample.count; ++i) {
				const auto& s = sample.instances[i];
				std::snprintf(line, sizeof(line), "[%08X s=%.3f age=%.2f/%.2fs t=%.3f anim=%d flags=%X]",
					s.formID, s.strength, s.age, s.duration, s.Time(), s.animatable ? 1 : 0, s.flags);
				out += line;
			}
			if (sample.truncated) out += "[truncated]";
			return out;
		}

		PresentFn g_originalPresent{ nullptr };
		bool g_inPresent{ false };

		double MonotonicSeconds()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		const std::string &NormalSource(const Layer &l)
		{
			return l.glass.dropletsMap.empty() ? l.normalMap : l.glass.dropletsMap;
		}
		const std::string &MaterialSource(const Layer &l)
		{
			return l.glass.rivuletsMap.empty() ? l.materialMap : l.glass.rivuletsMap;
		}

		std::string TextureKey(const std::string& filename)
		{
			std::error_code ec;auto p=std::filesystem::absolute(filename,ec);
			return (ec?std::filesystem::path(filename):p).lexically_normal().string();
		}

		// Everything the shader needs for one quad. Must stay 16-byte aligned in
		// size to match HLSL constant buffer packing.
		using QuadConstants=ShaderQuadConstants;
		static_assert(sizeof(QuadConstants) % 16 == 0, "D3D constant buffer alignment");

		float ConfigureLayerGeometry(const RenderOverlay& overlay,const RenderLayer& layer,
			unsigned width,unsigned height,unsigned textureWidth,unsigned textureHeight,float intensity,
			const MaterialProjection* projection,QuadConstants& q)
		{
			const bool grouped=!layer.definition.motionGroup.empty();
			const auto& lm=grouped?overlay.groupMotion.at(layer.definition.motionGroup):overlay.motion;
			const auto& motion=grouped?overlay.definition.motionGroups.at(layer.definition.motionGroup):overlay.definition.motion;
			ComputeLayerRect(layer.definition.anchor,float(width),float(height),float(textureWidth),float(textureHeight),q.rect);
			const float depth=layer.definition.oversized?std::clamp(layer.definition.depth,0.f,4.f):0.f;
			q.rect[0]+=2.f*(lm.offset.Dx()+(overlay.locomotion.dx+overlay.locomotion.accelDx*motion.accelerationGain)*motion.locomotionGain)*depth*intensity;
			q.rect[1]+=2.f*(lm.offset.Dy()+(overlay.locomotion.dy+overlay.locomotion.accelDy*motion.accelerationGain+overlay.locomotion.landDy*motion.landingGain)*motion.locomotionGain)*depth*intensity;
			const float aspect=float(width)/float(height);
			q.transform[0]=(lm.roll.value+overlay.locomotion.roll*motion.locomotionGain)*depth*intensity;
			q.transform[1]=aspect;
			const float rollLimit=(motion.rollGain>0.f?motion.maxRoll:0.f)+motion.locomotionGain;
			const float padding=std::sin(rollLimit)*std::max(aspect,1.f/aspect);
			ApplyLayerOverscan(layer.definition.anchor,layer.definition.oversized?(motion.maxOffset+motion.MovementBound()+padding)*depth:0.f,q.rect);
			const float fov=projection?ApplyCameraFovProjection(*projection,overlay.definition.referenceHorizontalFov,aspect,q.rect):1.f;
			q.uvScale[0]=q.uvScale[1]=1.f;
			return fov;
		}

		PipelineInputs ReadPipelineInputs()
		{
			PipelineInputs inputs;
			std::error_code shaderEC, cubeEC;
			inputs.shader = std::filesystem::last_write_time(paths::shader, shaderEC);
			inputs.cube = std::filesystem::last_write_time("Data/F4SE/Plugins/NativeOverlays/steel-environment.dds", cubeEC);
			inputs.shaderAvailable = !shaderEC;
			inputs.cubeAvailable = !cubeEC;
			return inputs;
		}


		HRESULT WINAPI PresentHook(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags)
		{
			// Re-entrancy guard: anything we do that triggers another Present
			// (or the game presenting mid-hook) must not recurse.
			if (g_inPresent) {
				return g_originalPresent(swapChain, syncInterval, flags);
			}
			g_inPresent = true;

			if (auto* renderer = Renderer::GetSingleton()) {
				// Drawing here, before the original Present, means we are last in
				// the frame. Exceptions must never escape into the game.
				__try {
					renderer->DrawFrame(swapChain);
				} __except (EXCEPTION_EXECUTE_HANDLER) {
					REX::ERROR("exception in the overlay draw; disabling");
					renderer->DisableRendering();
				}
			}

			HRESULT result = g_originalPresent(swapChain, syncInterval, flags);
			g_inPresent = false;
			return result;
		}
	}

	RenderOverlay Renderer::StageOverlay(OverlayDefinition definition)
		{
			RenderOverlay overlay;
			overlay.definition = std::move(definition);
			// Fail closed: a definition that declares a wearable stays hidden until a
			// script reports the equipment state, instead of flashing on at load.
			overlay.wornSatisfied = overlay.definition.when.wornSlots.empty();
			overlay.requestedPath = overlay.definition.sourcePath;
			overlay.interiorLighting.Initialize(overlay.definition.interiorLighting);
			overlay.environmentLighting.Initialize(overlay.definition.environmentLighting);
			if (overlay.environmentLighting.enabled) {
				const auto& env = overlay.definition.environmentLighting;
				REX::INFO("automatic environment '{}' source=actor rawDark={} rawBright={} gains={}..{} (author mapping; verify calibration)",
					overlay.definition.name,env.rawDark,env.rawBright,env.minGain,env.maxGain);
			}
			for (const auto& [name, profile] : overlay.definition.motionGroups)
				overlay.groupMotion.emplace(name, ViewMotion{});
			for (const auto& layer : overlay.definition.layers) {
				RenderLayer renderLayer;
				renderLayer.definition = layer;
				overlay.layers.push_back(std::move(renderLayer));
			}
			return overlay;
		}

	Renderer* Renderer::GetSingleton()
	{
		// F4SE plugins live for the process. Do not run worker joins, mutex
		// teardown or D3D Release from a CRT destructor under DLL loader lock;
		// process termination can already have killed a thread owning a mutex.
		// Session resources are explicitly cleared by ResetSession. Hot DLL
		// unload is unsupported; the OS reclaims this owner at process exit.
		static auto* const instance = new Renderer;
		return instance;
	}

	bool Renderer::Install()
	{
		if (_installed) {
			return true;
		}
		_materialDiagnostics.Start("Data/F4SE/Plugins/NativeOverlays/material-debug.json");
		{
			std::scoped_lock lock(_mutex);
			// Start CPU compilation before a visible overlay needs it. Never wait
			// for this worker here or inside a rendering hook.
			PrepareShaderBytecode(ReadPipelineInputs());
		}

		// We must hook the Present of the swapchain the GAME presents on.
		//
		// The obvious shortcut - create a throwaway device and read slot 8 of its
		// vtable - does not work here. Under Proton/DXVK a probe device can hand
		// back a wine-builtin swapchain whose vtable is not the one the game's
		// d3d11 swapchain uses; the hook then installs successfully on a function
		// nothing ever calls, logging "hook installed" and doing nothing. That
		// failure is silent, which is what makes it worth avoiding rather than
		// debugging later.
		// The engine already owns the live swapchain. Its vtable is the one the
		// game actually presents through, so it is the only safe source under
		// Proton/DXVK, and reading it needs no hook - so there is no bootstrap
		// problem.
		void* presentAddress = GetEnginePresent();
		if (const void* chain = GetEngineSwapChain(); chain) {
			REX::INFO("engine swapchain {:p}, Present {:p}", chain, presentAddress);
		}

		if (!presentAddress) {
			REX::ERROR("no engine swapchain yet; will retry on the next tick");
			return false;
		}

		// MH_ERROR_ALREADY_INITIALIZED is success: MinHook is process-wide and
		// more than one part of this plugin hooks things.
		const MH_STATUS initStatus = MH_Initialize();
		if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED) {
			REX::ERROR("MH_Initialize failed (status {})", static_cast<int>(initStatus));
			return false;
		}

		if (MH_CreateHook(presentAddress, reinterpret_cast<void*>(&PresentHook),
				reinterpret_cast<void**>(&g_originalPresent)) != MH_OK) {
			REX::ERROR("MH_CreateHook(Present) failed");
			return false;
		}

		if (MH_EnableHook(presentAddress) != MH_OK) {
			REX::ERROR("MH_EnableHook(Present) failed");
			return false;
		}

		REX::INFO("Present hook installed (vtable slot {}, target {:p})", kPresentSlot, presentAddress);
		_installed = true;
		return true;
	}

	bool Renderer::EnsureDevice()
	{
		if (_device && _context) {
			if (SUCCEEDED(_device->GetDeviceRemovedReason())) return true;
			ResetOutdoorSunVisibility();
			_device.Reset();_context.Reset();ReloadTextures(false);ResetMotion();
		}
		if (!_swapChain) {
			return false;
		}

		ID3D11Device* device = nullptr;
		if (FAILED(_swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) || !device) {
			return false;
		}

		ID3D11DeviceContext* context = nullptr;
		if (FAILED(device->GetDeviceRemovedReason())) { device->Release(); return false; }
		device->GetImmediateContext(&context);

		// Device reacquisition must not retain resources from the old device.
		ReloadTextures(false);
		_gpuProfiler.ResetDevice();
		_vs.Reset(); _ps.Reset(); _artworkPS.Reset(); _layout.Reset(); _sampler.Reset();
		_glowPS.Reset();_glowMaskPS.Reset();_glowCB.Reset();_glowMaskBlend.Reset();
		_haloPS.Reset();_haloBlend.Reset();
		_blendNormal.Reset(); _blendAdditive.Reset(); _blendFilter.Reset(); _quadCB.Reset(); _envCB.Reset(); _nvCB.Reset(); _whiteSRV.Reset();
		_reflectionEnvironment.Reset();_reflectionEnvironmentBytes=0;
		_sceneStudy.Reset();
		ResetSceneColor();_materialScene.Reset();
		_rasterizer.Reset(); _depthDisabled.Reset();
		_pipelineReady = false;
		_rtvDescLogged = 0;
		ResetMotion();
		_device.Attach(device);
		_context.Attach(context);

		REX::INFO("device={:p} context={:p}", static_cast<void*>(device), static_cast<void*>(context));
		return _device && _context;
	}

	void Renderer::TickTime()
	{
		// Real wall time, not game time, so the shader keeps animating while the
		// game is paused. Clamped per frame so a hitch cannot jump the animation.
		static auto last = std::chrono::steady_clock::now();
		const auto now = std::chrono::steady_clock::now();
		float dt = std::chrono::duration<float>(now - last).count();
		last = now;

		if (dt < 0.0f) {
			dt = 0.0f;
		}
		if (dt > 0.25f) {
			dt = 0.25f;
		}
		PollDefinitionReloads();
		TickDiagnosticProfiling();
		_elapsedSeconds += dt;
		++_frameCount;
		_lastDelta = dt;
		for (int channel = 0; channel < 3; ++channel)
			_ambient[channel].Update(_ambientTarget[channel], 0.3f, dt);
		_opacityFade.Update(dt);
		_opacity = _opacityFade.value;
		TickBreath();
		TickRain();
		TickEnvironmentLighting();
		RequestBloodTracking(std::any_of(_overlays.begin(),_overlays.end(),[](const auto& o) {
			return std::any_of(o.layers.begin(),o.layers.end(),[](const auto& l){return l.definition.blood.enabled;});
		}));
		TickBloodProbe(); // sole mutable mark consumer, under Renderer::_mutex
		const int camera=GetEngineCameraState();
		const unsigned openMenus = OpenMenuMask();
		for (auto& overlay : _overlays) {
			overlay.bloodAppearance.Observe(BloodLevel(),static_cast<std::uint64_t>(now.time_since_epoch().count()));
			const auto& policy=overlay.definition.when;
			overlay.cameraVisibility.Update(InstanceAllows(overlay, openMenus), Unrestricted(overlay),
				overlay.active?dt:0.f, CameraFadeInSeconds(overlay));
			if (overlay.handle != 0) overlay.opacity.Update(dt);
			overlay.interiorLighting.Update(dt);
			const bool visible = overlay.handle == 0 ? _visible : overlay.visible;
			const float alpha = overlay.handle == 0 ? _opacity : overlay.opacity.value;
			if (!visible || alpha<=0) {
				overlay.motion.Reset();overlay.locomotion.Reset();for(auto& [name,m]:overlay.groupMotion)m.Reset();
			}
			if (visible && alpha > 0.0f) {
				for (auto& layer : overlay.layers) {
					const auto& timeline = layer.definition.opacityTimeline;
					if (!overlay.active || !Drawable(layer) || timeline.keys.empty()) continue;
					const float end = timeline.keys.back().time;
					layer.timelineTime = timeline.loop && end > 0 ?
						std::fmod(layer.timelineTime + dt, end) : std::min(layer.timelineTime + dt, end);
				}
			}
		}
		if(!_textureRequests.empty() && !HasDrawableLayers()) {
			_textureWorker.CancelAll();_textureRequests.clear();
		}
	}

	void Renderer::TickBreath()
	{
		float yaw{}, pitch{};
		const void* state = nullptr;
		const bool ready = GetEngineViewAngles(yaw, pitch, state);
		const bool cameraChanged = state != _breathCameraState;
		_breathCameraState = state;
		bool needsSample = false;
		for (const auto& overlay : _overlays) {
			const bool visible = overlay.handle == 0 ? _visible : overlay.visible;
			if (ready && visible && overlay.breath.enabled)
				for (const auto& layer : overlay.layers) needsSample |= layer.definition.breath;
		}
		if (needsSample) RequestMovementSample();
		const auto movement = needsSample ? ReadMovementSample() : MovementSample{};
		const float speed = std::hypot(movement.right, movement.forward);
		for (auto& overlay : _overlays) {
			const bool visible = overlay.handle == 0 ? _visible : overlay.visible;
			const float alpha = overlay.handle == 0 ? _opacity : overlay.opacity.value;
			if (!ready || !visible || alpha <= 0 || cameraChanged) overlay.breath.Reset();
			if (ready && visible && alpha > 0)
				overlay.breath.Update(_lastDelta, movement.valid, speed, movement.sprinting);
		}
	}

	void Renderer::TickRain()
	{
		float yaw{},pitch{};const void* state=nullptr;
		const bool cameraReady=GetEngineViewAngles(yaw,pitch,state);
		bool requested=false;
		for(const auto& o:_overlays) {
			const bool visible=o.handle==0 ? _visible && _opacity>0 : o.visible && o.opacity.value>0;
			if(cameraReady && visible && o.rain.enabled)
				for(const auto& l:o.layers)requested|=l.definition.glass.enabled && l.definition.glass.rainStrength>0;
		}
		if(requested)RequestWeatherSample();
		const auto weather=requested ? ReadWeatherSample() : WeatherSample{};
		if(!cameraReady)return; // menus freeze water; they are not a weather event
		for(auto& o:_overlays) {
			const bool visible=o.handle==0 ? _visible && _opacity>0 : o.visible && o.opacity.value>0;
			o.rain.Update(_lastDelta,visible ? weather : WeatherSample{},MonotonicSeconds(),visible && o.active);
		}
	}

	bool Renderer::SetInstanceRainEnabled(const std::string& owner,std::int32_t handle,bool enabled)
	{
		std::scoped_lock lock(_mutex);auto* instance=FindInstance(owner,handle);
		if(!instance)return false;instance->rain.enabled=enabled;return true;
	}

	bool Renderer::SetInstanceRainExposure(const std::string& owner,std::int32_t handle,float exposure)
	{
		std::scoped_lock lock(_mutex);auto* instance=FindInstance(owner,handle);
		return instance && instance->rain.SetExposure(exposure);
	}

	bool Renderer::SetInstanceBreathEnabled(const std::string& owner, std::int32_t handle, bool enabled)
	{
		std::scoped_lock lock(_mutex);
		auto* instance = FindInstance(owner, handle);
		if (!instance) return false;
		if (instance->breath.enabled != enabled)
			REX::INFO("instance {} breath {} (owner '{}')", handle, enabled ? "enabled" : "disabled", owner);
		instance->breath.enabled = enabled;
		return true;
	}

	bool Renderer::SetInstanceLightColor(const std::string& owner, std::int32_t handle, int slot, float red, float green, float blue)
	{
		std::scoped_lock lock(_mutex);
		auto* instance = FindInstance(owner, handle);
		if(!instance || slot<0 || slot>=2 || !instance->interiorLighting.lights[slot].Set({red,green,blue}))return false;
		instance->lightOverride[slot]=true;return true;
	}

	bool Renderer::SetInstanceInteriorAmbient(const std::string& owner, std::int32_t handle, float red, float green, float blue)
	{
		std::scoped_lock lock(_mutex);
		auto* instance = FindInstance(owner, handle);
		if(!instance || !instance->interiorLighting.ambient.Set({red,green,blue}))return false;
		instance->ambientOverride=true;return true;
	}

	bool Renderer::SetInstanceAutoLighting(const std::string& owner, std::int32_t handle, bool enabled)
	{
		std::scoped_lock lock(_mutex);
		auto* instance = FindInstance(owner, handle);
		if (!instance || (enabled && !instance->definition.environmentLighting.configured)) return false;
		if (instance->environmentLighting.enabled != enabled)
			REX::INFO("instance {} automatic environment {}",handle,enabled ? "enabled" : "disabled");
		instance->environmentLighting.enabled = enabled;
		instance->autoLightOverride=true;
		return true;
	}

	bool Renderer::CaptureEnvironmentLight(float seconds)
	{
		std::scoped_lock lock(_mutex);
		if (!std::isfinite(seconds) || seconds < 0) return false;
		_lightCaptureUntil = seconds > 0 ? MonotonicSeconds() + std::min(seconds,120.0f) : 0;
		_lightCaptureNextLog = 0;
		REX::INFO("environment capture {} ({} seconds requested, maximum 120)",seconds > 0 ? "armed" : "stopped",seconds);
		return true;
	}

	void Renderer::TickEnvironmentLighting()
	{
		float yaw{}, pitch{};
		const void* state = nullptr;
		const double now = MonotonicSeconds();
		const auto settings=GetRuntimeSettings();
		// Retired controls cannot reactivate the old directional experiment.
		_directionalPoc=false;
		{
#if defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
			const bool requested=false; // This flavor never enables the native engine-light candidate.
#else
			const bool requested=settings.engineLighting;
#endif
			if(requested!=_engineLighting) {
				_engineLighting=requested;_engineLightingLog=0;
				_engineLightingFrames=_engineLightingActive=0;
				EnableEngineLightingCapture(requested);
				REX::INFO("engine lighting {} (settings; authored rig preserved)",requested ? "enabled" : "disabled");
			}
		}
		{
			const bool requested=settings.diagnostics;
			if(requested!=_nvProbe) {
				_nvProbe=requested;_nvProbeLog=0;_nvLastLogged={};
				EnableNightVisionProbe(requested);
			}
		}
		_directionalAudit=false;_directionalInput={};
		if(_directionalPoc && !_engineLighting) {
			RequestSunLightSample();RequestLightCameraSample();
			const auto skyLight=ReadSunLightSample();
			const auto cameraLight=ReadLightCameraSample();
			const double sampleNow=MonotonicSeconds(); // after snapshots, never manufacture a future timestamp
			_directionalInput=BuildDirectionalLight(skyLight,cameraLight,sampleNow);
			if(now>=_directionalLog) {
				_directionalLog=now+1;_directionalAudit=true;
				REX::INFO("directional lighting PoC: {} viewToLight=({:.3f},{:.3f},{:.3f}) rgb=({:.3f},{:.3f},{:.3f})",
					_directionalInput.reason,_directionalInput.towardLight[0],_directionalInput.towardLight[1],_directionalInput.towardLight[2],
					_directionalInput.color[0],_directionalInput.color[1],_directionalInput.color[2]);
				REX::INFO("directional source audit: sunStatus={} age={:.3f}s ray=({:.3f},{:.3f},{:.3f}) cameraValid={} age={:.3f}s outdoors={} forward=({:.3f},{:.3f},{:.3f}) up=({:.3f},{:.3f},{:.3f}) right=({:.3f},{:.3f},{:.3f})",
					SunReadStatusName(skyLight.status),skyLight.timestamp>0 ? sampleNow-skyLight.timestamp : -1.,
					skyLight.worldRay[0],skyLight.worldRay[1],skyLight.worldRay[2],cameraLight.valid,
					cameraLight.timestamp>0 ? sampleNow-cameraLight.timestamp : -1.,cameraLight.outdoors,
					cameraLight.rows[0][0],cameraLight.rows[0][1],cameraLight.rows[0][2],
					cameraLight.rows[1][0],cameraLight.rows[1][1],cameraLight.rows[1][2],
					cameraLight.rows[2][0],cameraLight.rows[2][1],cameraLight.rows[2][2]);
			}
		}
		const bool capture = now < _lightCaptureUntil;
		bool automaticVisible = false;
		for (const auto& overlay : _overlays) {
			const bool visible = overlay.handle == 0 ? _visible : overlay.visible;
			const float alpha = overlay.handle == 0 ? _opacity : overlay.opacity.value;
			if (visible && alpha > 0 && overlay.environmentLighting.enabled)
				for (const auto& layer : overlay.layers) automaticVisible |= layer.definition.lighting;
		}
		// Capture must sample camera context even with automatic lighting off.
		const bool viewValid = (capture || automaticVisible) && GetEngineViewAngles(yaw,pitch,state) &&
			std::isfinite(yaw) && std::isfinite(pitch);
		if (!viewValid) yaw = pitch = std::numeric_limits<float>::quiet_NaN();
		const bool ready = automaticVisible && viewValid;
		if (capture || ready) RequestEnvironmentLightSample();
		const auto sample = capture || ready ? ReadEnvironmentLightSample() : EnvironmentLightSample{};
		if (capture) RequestSunLightSample();
		for (auto& overlay : _overlays) {
			const bool visible = overlay.handle == 0 ? _visible : overlay.visible;
			const float alpha = overlay.handle == 0 ? _opacity : overlay.opacity.value;
			// Freeze enabled auto gain while menus/hidden; disable still restores
			// neutral smoothly, without overwriting the manual shared gain.
			if (!overlay.environmentLighting.enabled || (ready && visible && alpha > 0))
				overlay.environmentLighting.Update(_lastDelta,sample,overlay.definition.environmentLighting);
		}
		// Diagnostics observe the same actor sample and smoothed gain used for
		// drawing. Never resample synchronously or change layer coverage here.
		if (settings.diagnostics && ready && now >= _environmentDiagnosticNextLog) {
			_environmentDiagnosticNextLog = now + 2.0;
			for (const auto& overlay : _overlays) {
				const bool visible = overlay.handle == 0 ? _visible : overlay.visible;
				const float alpha = overlay.handle == 0 ? _opacity : overlay.opacity.value;
				if (!visible || alpha <= 0 || !overlay.environmentLighting.enabled) continue;
				const auto& config = overlay.definition.environmentLighting;
				REX::INFO("environment diagnostic: owner='{}' handle={} raw={:.4f} valid={} fresh={} age={:.3f}s target={:.4f} gain={:.4f} manual=({:.4f},{:.4f},{:.4f}) opacity={:.4f} rawRange=({:.1f},{:.1f}) gainRange=({:.4f},{:.4f})",
					overlay.owner,overlay.handle,sample.level,sample.valid,sample.Fresh(now),
					sample.timestamp > 0 ? now-sample.timestamp : -1.0,
					sample.valid ? MapEnvironmentLight(sample.level,config) : config.fallbackGain,
					overlay.environmentLighting.gain,_ambient[0].value,_ambient[1].value,_ambient[2].value,
					alpha,config.rawDark,config.rawBright,config.minGain,config.maxGain);
			}
		}
		if (capture && now >= _lightCaptureNextLog) {
			_lightCaptureNextLog = now + 1;
			REX::INFO("environment capture: raw={} valid={} age={}s (actor source; calibration required)",
				sample.level,sample.valid,sample.timestamp > 0 ? MonotonicSeconds()-sample.timestamp : -1.0);
			if (capture) {
				const auto sun = ReadSunLightSample();
				REX::INFO("sun probe: status={} valid={} age={:.3f}s layout={} sun={} light={} cloud={} node={} direction={} rot={}/{} translate={} color={} dimmer={:.3f} rgb=({:.3f},{:.3f},{:.3f})",
					SunReadStatusName(sun.status),sun.valid,sun.timestamp > 0 ? MonotonicSeconds()-sun.timestamp : -1.0,
					sun.layoutVerified,sun.sunVerified,sun.lightVerified,sun.cloudVerified,sun.nodeVerified,sun.directionValid,
					sun.localRotationValid,sun.worldRotationValid,sun.translateValid,sun.colorValid,
					sun.dimmer,sun.diffuse[0],sun.diffuse[1],sun.diffuse[2]);
				REX::INFO("sun probe layout: offsets sky={} sun={} node={} localRot={} worldRot={}",
					sun.skyOffset,sun.sunOffset,sun.nodeOffset,sun.localRotationValid,sun.worldRotationValid);
				REX::INFO("sun probe raw: localRows=({:.3f},{:.3f},{:.3f})({:.3f},{:.3f},{:.3f})({:.3f},{:.3f},{:.3f}) worldRows=({:.3f},{:.3f},{:.3f})({:.3f},{:.3f},{:.3f})({:.3f},{:.3f},{:.3f}) local=({:.1f},{:.1f},{:.1f}) world=({:.1f},{:.1f},{:.1f}) view valid={} yaw={:.4f} pitch={:.4f}",
					sun.localRotate[0][0],sun.localRotate[0][1],sun.localRotate[0][2],sun.localRotate[1][0],sun.localRotate[1][1],sun.localRotate[1][2],
					sun.localRotate[2][0],sun.localRotate[2][1],sun.localRotate[2][2],sun.worldRotate[0][0],sun.worldRotate[0][1],sun.worldRotate[0][2],
					sun.worldRotate[1][0],sun.worldRotate[1][1],sun.worldRotate[1][2],sun.worldRotate[2][0],sun.worldRotate[2][1],sun.worldRotate[2][2],
					sun.local[0],sun.local[1],sun.local[2],sun.world[0],sun.world[1],sun.world[2],viewValid,yaw,pitch);
			}
		} else if (!capture && _lightCaptureUntil > 0) {
			_lightCaptureUntil = 0;
			REX::INFO("environment capture finished");
		}
	}

	bool Renderer::SetAmbientLight(float red, float green, float blue)
	{
		std::scoped_lock lock(_mutex);
		if (!std::isfinite(red) || !std::isfinite(green) || !std::isfinite(blue)) return false;
		_ambientTarget[0] = std::clamp(red, 0.0f, 4.0f);
		_ambientTarget[1] = std::clamp(green, 0.0f, 4.0f);
		_ambientTarget[2] = std::clamp(blue, 0.0f, 4.0f);
		return true;
	}

	void Renderer::SetMotionIntensity(float value)
	{
		std::scoped_lock lock(_mutex);
		_motionIntensity = std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
		if (_motionIntensity == 0.0f) ResetMotion();
	}

	float Renderer::GetMotionIntensity() const
	{
		std::scoped_lock lock(_mutex);
		return _motionIntensity;
	}

	void Renderer::ResetMotion()
	{
		std::scoped_lock lock(_mutex);
		for (auto& overlay : _overlays) {
			overlay.motion.Reset();
			overlay.locomotion.Reset();
			for (auto& [name, motion] : overlay.groupMotion) motion.Reset();
		}
		_lastCameraState = nullptr;
	}

	void Renderer::TickMotion()
	{
		float yaw = 0.0f, pitch = 0.0f;
		const void* state = nullptr;
		if (_motionIntensity == 0.0f || !GetEngineViewAngles(yaw, pitch, state)) {
			ResetMotion();
			return;
		}
		if (_lastCameraState != state) {
			ResetMotion();
			_lastCameraState = state;
		}
		bool needsMovement = false;
		for (const auto& overlay : _overlays) {
			if (!(overlay.handle==0 ? (_visible && _opacity>0) : (overlay.visible && overlay.opacity.value>0))) continue;
			needsMovement |= overlay.definition.motion.locomotionGain > 0;
			for (const auto& [name, m] : overlay.definition.motionGroups)
				needsMovement |= m.locomotionGain > 0;
		}
		if (needsMovement) RequestMovementSample();
		const auto movement = needsMovement ? ReadMovementSample() : MovementSample{};
		for (auto& overlay : _overlays) {
			if (!(overlay.handle==0 ? (_visible && _opacity>0) : (overlay.visible && overlay.opacity.value>0))) continue;
			overlay.locomotion.Update(movement, _lastDelta, 1.0f);
			const auto& m = overlay.definition.motion;
			overlay.motion.Update(yaw, pitch, _lastDelta, m.gain,
				m.turnLag, m.maxOffset, false, m.rollGain, m.maxRoll);
			for (auto& [name, state] : overlay.groupMotion) {
				const auto& profile = overlay.definition.motionGroups.at(name);
				state.Update(yaw, pitch, _lastDelta, profile.gain, profile.turnLag,
					profile.maxOffset, false, profile.rollGain, profile.maxRoll);
			}
		}
	}

	const char* Renderer::EffectName(int index)
	{
		if (index < 0 || index >= kEffectCount) {
			return "?";
		}
		return kEffects[index].name;
	}

	void Renderer::TickEffects(float dt)
	{
		// Automatic cycling, so a set of effects can be reviewed by watching for
		// a while rather than pressing anything.
		if (_autoCycle) {
			_effectTimer += dt;
			// Long enough to actually judge each effect, short enough to see them
			// all within a minute and a half.
			constexpr float kHoldSeconds = 9.0f;
			if (_effectTimer >= kHoldSeconds) {
				_effectTimer = 0.0f;
				_effectIndex = (_effectIndex + 1) % kEffectCount;
				REX::INFO("effect {} ({})", _effectIndex, EffectName(_effectIndex));
			}
		}

		// Manual step: write/touch this file to advance and stop the timer.
		if(!GetRuntimeSettings().diagnostics) return;
		static const char* kTrigger = paths::nextEffect;
		std::error_code ec;
		const auto stamp = std::filesystem::last_write_time(kTrigger, ec);
		if (!ec) {
			if (_triggerStamp == std::filesystem::file_time_type{}) {
				_triggerStamp = stamp;
			} else if (stamp != _triggerStamp) {
				_triggerStamp = stamp;
				_autoCycle = false;
				_effectIndex = (_effectIndex + 1) % kEffectCount;
				REX::INFO("effect {} ({}) [manual]", _effectIndex, EffectName(_effectIndex));
			}
		}
	}

	bool Renderer::ReloadShaderIfChanged()
	{
		// Shader is compiled from disk at startup, so editing it requires a
		// recompile. Watching the mtime makes iteration possible without
		// restarting the game, which matters for anything animated.
		static const char* kPath = paths::shader;

		std::error_code ec;
		const auto stamp = std::filesystem::last_write_time(kPath, ec);
		if (ec) {
			return false;
		}
		if (_shaderStamp == std::filesystem::file_time_type{}) {
			_shaderStamp = stamp;
			return false;
		}
		if (stamp == _shaderStamp) {
			return false;
		}

		_shaderStamp = stamp;
		REX::INFO("layer.hlsl changed on disk; recompiling");
		_pipelineReady = false;
		_vs.Reset();
		_ps.Reset();_artworkPS.Reset();
		return true;
	}

	void Renderer::PrepareShaderBytecode(const PipelineInputs& inputs)
	{
		if (_shaderTicket && _shaderInputs.shader == inputs.shader &&
			_shaderInputs.shaderAvailable == inputs.shaderAvailable) return;
		_shaderInputs = inputs;
		_shaderTicket = _shaderWorker.Request();
		if (_shaderTicket) REX::INFO("shader bytecode queued: ticket={} (background CPU compile)", _shaderTicket);
	}

	bool Renderer::EnsurePipelineObjects()
	{
		if (_pipelineReady) return true;
		const auto inputs = ReadPipelineInputs();
		PrepareShaderBytecode(inputs);
		const auto bytecode = _shaderWorker.Peek(_shaderTicket);
		// Pending is NOT a failed attempt: no compiler wait, no GPU work and no
		// retry latch while the worker is still preparing the current source.
		if (!bytecode.ready || !_pipelineRetry.Allow(inputs)) return false;
		PipelineAttempt attempt(_pipelineRetry, inputs);
		if (!bytecode.result || !bytecode.result->error.empty()) {
			REX::ERROR("shader preparation failed: {}", bytecode.result ? bytecode.result->error : "worker allocation failed");
			return false;
		}
		const auto& prepared = *bytecode.result;
		const auto& source = prepared.source;
		if (prepared.fallback) REX::WARN("layer.hlsl not found; using the embedded fallback");
		else REX::INFO("shader source: {} (prepared on worker)", paths::shader);
		const double gpuStart = MonotonicSeconds();

		if (FAILED(_device->CreateVertexShader(prepared.vertex.data(), prepared.vertex.size(), nullptr, &_vs))) {
			REX::ERROR("CreateVertexShader failed");
			return false;
		}
		if (FAILED(_device->CreatePixelShader(prepared.pixel.data(), prepared.pixel.size(), nullptr, &_ps))) {
			REX::ERROR("CreatePixelShader failed");
			return false;
		}

		_artworkPS.Reset();
		if(!prepared.artworkError.empty())REX::WARN("artwork specialization unavailable: {}; using PSMain",prepared.artworkError);
		if(!prepared.artwork.empty() && FAILED(_device->CreatePixelShader(prepared.artwork.data(),prepared.artwork.size(),nullptr,&_artworkPS)))
			REX::WARN("artwork specialization GPU creation failed; using PSMain");
		REX::INFO("artwork specialization: ready={} bytes={} compile={:.3f}ms (fallback=PSMain)",bool(_artworkPS),prepared.artwork.size(),prepared.artworkMs);

		// Linear sampling, clamped: an overlay must not tile at the edges.
		D3D11_SAMPLER_DESC samp{};
		samp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		samp.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
		samp.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
		samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		samp.MaxLOD = D3D11_FLOAT32_MAX;
		if (FAILED(_device->CreateSamplerState(&samp, &_sampler))) {
			REX::ERROR("CreateSamplerState failed");
			return false;
		}

		// The game's HUD target is R11G11B10_FLOAT: linear, and with no alpha
		// channel at all. So the shader premultiplies rgb by its own alpha and
		// the blend is ONE / INV_SRC_ALPHA. Straight SRC_ALPHA alpha blending
		// would multiply the colour by alpha a second time and, worse, depend on
		// a destination alpha channel that does not exist.
		D3D11_BLEND_DESC blend{};
		blend.RenderTarget[0].BlendEnable = TRUE;
		blend.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
		blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
		blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
		blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
		blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
		blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

		if (FAILED(_device->CreateBlendState(&blend, &_blendNormal))) {
			REX::ERROR("CreateBlendState(normal) failed");
			return false;
		}

		blend.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;  // additive (premultiplied)
		if (FAILED(_device->CreateBlendState(&blend, &_blendAdditive))) {
			REX::ERROR("CreateBlendState(additive) failed");
			return false;
		}

		// Multiplicative transmission needs no scene copy on dry glass.
		blend.RenderTarget[0].SrcBlend=D3D11_BLEND_ZERO;
		blend.RenderTarget[0].DestBlend=D3D11_BLEND_SRC_COLOR;
		blend.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ZERO;
		blend.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_ONE;
		blend.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_RED|D3D11_COLOR_WRITE_ENABLE_GREEN|D3D11_COLOR_WRITE_ENABLE_BLUE;
		if(FAILED(_device->CreateBlendState(&blend,&_blendFilter))) {REX::ERROR("CreateBlendState(glass filter) failed");return false;}

		D3D11_BUFFER_DESC cb{};
		cb.ByteWidth = sizeof(QuadConstants);
		cb.Usage = D3D11_USAGE_DYNAMIC;
		cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(_device->CreateBuffer(&cb, nullptr, &_quadCB))) {
			REX::ERROR("CreateBuffer(quad) failed");
			return false;
		}

		// Separate engine-lighting buffer: PS b1. Quad retains ABI 3 and 272
		// bytes, so an environment-lighting problem cannot resize or reinterpret
		// the accepted per-layer constants.
		D3D11_BUFFER_DESC envDesc{};
		envDesc.ByteWidth = sizeof(ShaderEnvironmentConstants);
		envDesc.Usage = D3D11_USAGE_DYNAMIC;
		envDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		envDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(_device->CreateBuffer(&envDesc, nullptr, &_envCB))) {
			REX::ERROR("CreateBuffer(environment) failed");
			return false;
		}

		// Evaluated night-vision parameters: PS b2, 64 bytes. An unbound buffer
		// reads as zero, which the shader treats as "no grading".
		D3D11_BUFFER_DESC nvDesc{};
		nvDesc.ByteWidth = sizeof(ShaderNightVisionConstants);
		nvDesc.Usage = D3D11_USAGE_DYNAMIC;
		nvDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		nvDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(_device->CreateBuffer(&nvDesc, nullptr, &_nvCB))) {
			REX::ERROR("CreateBuffer(night vision) failed");
			return false;
		}

		// Optional NV illumination has its own entries/buffer. Failure disables
		// only this addition, never the existing NV/world/artwork pipeline.
		_glowPS.Reset();_glowMaskPS.Reset();_glowCB.Reset();_glowMaskBlend.Reset();
		if(!prepared.glowError.empty()) REX::WARN("NV glow disabled: {}",prepared.glowError);
		if(!prepared.glow.empty() && !prepared.glowMask.empty()) {
			nvDesc.ByteWidth=sizeof(ShaderNightVisionGlowConstants);
			D3D11_BLEND_DESC mask{};
			auto& rt=mask.RenderTarget[0];rt.BlendEnable=TRUE;
			rt.SrcBlend=rt.SrcBlendAlpha=D3D11_BLEND_ZERO;
			rt.DestBlend=rt.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
			rt.BlendOp=rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
			if(FAILED(_device->CreatePixelShader(prepared.glow.data(),prepared.glow.size(),nullptr,&_glowPS)) ||
				FAILED(_device->CreatePixelShader(prepared.glowMask.data(),prepared.glowMask.size(),nullptr,&_glowMaskPS)) ||
				FAILED(_device->CreateBuffer(&nvDesc,nullptr,&_glowCB)) || FAILED(_device->CreateBlendState(&mask,&_glowMaskBlend))) {
				_glowPS.Reset();_glowMaskPS.Reset();_glowCB.Reset();_glowMaskBlend.Reset();
				REX::WARN("NV glow disabled: optional GPU object creation failed");
			}
		}

		_haloPS.Reset();_haloBlend.Reset();
		if(!prepared.haloError.empty())REX::WARN("NV halation disabled: {}",prepared.haloError);
		if(!prepared.halo.empty() && _glowCB) {
			D3D11_BLEND_DESC add{};auto& rt=add.RenderTarget[0];rt.BlendEnable=TRUE;
			rt.SrcBlend=rt.DestBlend=rt.DestBlendAlpha=D3D11_BLEND_ONE;
			rt.SrcBlendAlpha=D3D11_BLEND_ZERO;rt.BlendOp=rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;
			rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_RED|D3D11_COLOR_WRITE_ENABLE_GREEN|D3D11_COLOR_WRITE_ENABLE_BLUE;
			if(FAILED(_device->CreatePixelShader(prepared.halo.data(),prepared.halo.size(),nullptr,&_haloPS)) ||
				FAILED(_device->CreateBlendState(&add,&_haloBlend))) {
				_haloPS.Reset();_haloBlend.Reset();REX::WARN("NV halation disabled: optional GPU objects failed");
			}
		}

		// 1x1 white texture: the NV scene pass needs a bound t0 that contributes
		// nothing, so no other layer's texture can leak into it.
		{
			const std::uint32_t pixel=0xFFFFFFFFu;
			D3D11_TEXTURE2D_DESC whiteDesc{};
			whiteDesc.Width=whiteDesc.Height=1;whiteDesc.MipLevels=whiteDesc.ArraySize=1;
			whiteDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;whiteDesc.SampleDesc.Count=1;
			whiteDesc.Usage=D3D11_USAGE_IMMUTABLE;whiteDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
			D3D11_SUBRESOURCE_DATA whiteData{&pixel,4,4};
			Microsoft::WRL::ComPtr<ID3D11Texture2D> white;
			if(FAILED(_device->CreateTexture2D(&whiteDesc,&whiteData,&white))) {REX::ERROR("CreateTexture2D(white) failed");return false;}
			if(FAILED(_device->CreateShaderResourceView(white.Get(),nullptr,&_whiteSRV))) {REX::ERROR("CreateShaderResourceView(white) failed");return false;}
		}

		// Optional shared steel environment trial. Bounded 64px HDR cube (256 KiB).
		// Separate from per-layer DDS resources; absence keeps the analytic fallback.
		{
			std::ifstream file("Data/F4SE/Plugins/NativeOverlays/steel-environment.dds",std::ios::binary|std::ios::ate);
			if(file) {
				if(file.tellg()!=262276) {REX::ERROR("reflection environment: invalid file size");return false;}
				std::vector<std::uint8_t> data(262276);file.seekg(0);
				if(!file.read(reinterpret_cast<char*>(data.data()),data.size())) {REX::ERROR("reflection environment: read failed");return false;}
				Microsoft::WRL::ComPtr<ID3D11Resource> resource;
				Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
				if(FAILED(DirectX::CreateDDSTextureFromMemory(_device.Get(),data.data(),data.size(),&resource,&view))) {
					REX::ERROR("reflection environment: DDS upload failed");return false;
				}
				Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
				if(FAILED(resource.As(&texture))) return false;
				D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
				if(desc.Width!=64 || desc.Height!=64 || desc.MipLevels!=7 || desc.ArraySize!=6
					|| desc.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT || !(desc.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE)) {
					REX::ERROR("reflection environment: unexpected cube layout");return false;
				}
				_reflectionEnvironment=view;_reflectionEnvironmentBytes=262128;
				REX::INFO("reflection environment: ready world-space cube=64 mips=7 linear=RGBA16F bytes=262128 slot=t4");
			} else REX::INFO("reflection environment: absent; analytic fallback retained");
		}

		// Both states must be set explicitly. Leaving them inherited from the
		// engine means our screen-space quads inherit the game's last rasterizer
		// and depth state - normally depth-testing against a stale depth buffer
		// and often scissor-enabled with a stale rect, either of which discards
		// every pixel while every other step reports success.
		D3D11_RASTERIZER_DESC rs{};
		rs.FillMode = D3D11_FILL_SOLID;
		rs.CullMode = D3D11_CULL_NONE;          // winding must not matter
		rs.FrontCounterClockwise = FALSE;
		rs.DepthClipEnable = TRUE;
		rs.ScissorEnable = FALSE;               // a stale scissor rect clips everything
		rs.MultisampleEnable = FALSE;
		rs.AntialiasedLineEnable = FALSE;
		if (FAILED(_device->CreateRasterizerState(&rs, &_rasterizer))) {
			REX::ERROR("CreateRasterizerState failed");
			return false;
		}

		D3D11_DEPTH_STENCIL_DESC ds{};
		ds.DepthEnable = FALSE;                 // pure 2D screen-space draw
		ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		ds.DepthFunc = D3D11_COMPARISON_ALWAYS;
		ds.StencilEnable = FALSE;
		if (FAILED(_device->CreateDepthStencilState(&ds, &_depthDisabled))) {
			REX::ERROR("CreateDepthStencilState failed");
			return false;
		}

		attempt.Success();
		_pipelineReady = true;
		_directionalVisibilityShaderAvailable=source.find("#define NATIVE_OVERLAYS_DIRECTIONAL_VISIBILITY_ABI 1")!=std::string::npos;
		_heightShadowShaderAvailable=source.find("#define NATIVE_OVERLAYS_HEIGHT_SHADOW_ABI 1")!=std::string::npos;
		_glassShaderAvailable=source.find("#define NATIVE_OVERLAYS_GLASS_ABI 3")!=std::string::npos;
		_sceneShadowAttenuationAvailable=source.find("#define NATIVE_OVERLAYS_SCENE_VISIBILITY_ABI 3")!=std::string::npos;
		_sceneVisibilityShaderAvailable=_sceneShadowAttenuationAvailable || source.find("#define NATIVE_OVERLAYS_SCENE_VISIBILITY_ABI 2")!=std::string::npos;
		if(!_glassShaderAvailable) REX::WARN("glass compositor disabled: shader lacks GLASS_ABI 3 (safe legacy/fallback rendering)");
		REX::INFO("pipeline objects created: setup={:.3f}ms backgroundSource={:.3f}ms backgroundVS={:.3f}ms backgroundPS={:.3f}ms backgroundGlow={:.3f}ms",
			(MonotonicSeconds()-gpuStart)*1000,prepared.sourceMs,prepared.vertexMs,prepared.pixelMs,prepared.glowMs);
		REX::INFO("shader cache: enabled={} hits={} misses={} rejected={} writeFailures={} workerIO={:.3f}ms haloCompile={:.3f}ms",
			prepared.cacheEnabled,prepared.cacheHits,prepared.cacheMisses,prepared.cacheRejected,prepared.cacheWriteFailures,prepared.cacheMs,prepared.haloMs);
		return true;
	}

	void Renderer::SetOverlays(std::vector<OverlayDefinition> definitions)
	{
		std::scoped_lock lock(_mutex);
		++_defaultRequestSerial;
		_pendingDefault.clear();
		_pendingPath.clear();
		std::erase_if(_overlays, [](const auto &o) { return o.handle == 0 && !o.active; });
		_hasPendingDefault = !definitions.empty();
		_defaultResourceReload=false;
		_lastError.clear();
		_texturesLoaded = false;
		if (definitions.empty())
		{
			std::erase_if(_overlays, [](const auto &o) { return o.handle == 0; });
			_activePath.clear();
		}
		for (auto &def : definitions)
		{
			REX::INFO("overlay '{}' staged atomically with {} layer(s)", def.name, def.layers.size());
			_pendingDefault.push_back(StageOverlay(std::move(def)));
		}
		PruneTextureRequests();
		// Current default keeps drawing until its complete replacement is ready.
	}

	bool Renderer::Drawable(const RenderLayer &layer)
	{
		// An engine-driven blood layer has nothing to draw while the game reports
		// no blood, so it costs no draw call and cannot show stale artwork.
		if (layer.definition.blood.enabled && BloodFactor(layer) <= 0.0f) return false;
		return layer.texture && (NormalSource(layer.definition).empty() || layer.normalMap) &&
			   (MaterialSource(layer.definition).empty() || layer.materialMap) &&
			   (layer.definition.blood.flowMap.empty() || layer.flowMap) &&
			   (layer.definition.blood.flowMask.empty() || layer.flowMask);
	}

	float Renderer::BloodFactor(const RenderLayer &layer)
	{
		const auto &blood = layer.definition.blood;
		if (!blood.enabled) return 1.0f;
		const float level = BloodLevel();
		return level > blood.threshold ? level * blood.maxOpacity : 0.0f;
	}

	std::size_t Renderer::ResidentTextureBytes()
	{
		std::unordered_set<ID3D11ShaderResourceView *> live;
		for (const auto *list : {&_overlays, &_pendingDefault, &_pendingOwned})
			for (const auto &o : *list)
				for (const auto &l : o.layers)
					for (auto *v : {l.texture.Get(), l.normalMap.Get(), l.materialMap.Get(), l.flowMap.Get(), l.flowMask.Get(),
									l.stagedTexture.Get(), l.stagedNormal.Get(), l.stagedMaterial.Get(), l.stagedFlow.Get(), l.stagedFlowMask.Get()})
						if (v)
							live.insert(v);
		for (const auto &[key, c] : _textureCache)
			live.insert(c.view.Get());
		std::size_t bytes = 0;
		std::erase_if(_textureBytes,
					  [&](const auto &entry)
					  {
						  if (!live.contains(entry.first))
							  return true;
						  bytes += entry.second;
						  return false;
					  });
		for(const auto* list:{&_overlays,&_pendingDefault,&_pendingOwned})
			for(const auto& overlay:*list) bytes+=overlay.glowField.bytes+overlay.haloField.bytes;
		const auto resident=bytes+_sceneBytes+_materialScene.bytes+_reflectionEnvironmentBytes;
		_residentPeakBytes=std::max(_residentPeakBytes,resident);
		return resident;
	}

	std::size_t Renderer::ResidentBudgetBytes() const noexcept {return std::size_t(GetRuntimeSettings().residentBudgetMiB)*1024*1024;}

	void Renderer::TrimTextureCache(std::size_t incoming)
	{
		// Reflection is optional; never let it starve the existing DDS or
		// glass/NV copy. Callers are loading resources or have unbound t3
		// before optical allocation; do not modify borrowed engine state here.
		if(ResidentTextureBytes()+incoming>ResidentBudgetBytes())
			for(auto* list:{&_overlays,&_pendingDefault,&_pendingOwned})
				for(auto& overlay:*list){overlay.glowField.Reset();overlay.haloField.Reset();}
		if(_materialScene.bytes && MaterialSceneMustYield(ResidentTextureBytes(),incoming,ResidentBudgetBytes())) {
			_materialScene.Reset();_materialScene.status="priority-budget";
		}
		auto cacheBytes = [&]
		{
			std::size_t n = 0;
			for (const auto &[key, c] : _textureCache)
				n += c.bytes;
			return n;
		};
		while (!_textureCache.empty() && (_textureCache.size() > 32 || cacheBytes() > kCacheBytes ||
										  ResidentTextureBytes() + incoming > ResidentBudgetBytes()))
		{
			auto it =
				std::min_element(_textureCache.begin(), _textureCache.end(), [](const auto &a, const auto &b)
								 { return a.second.lastUse < b.second.lastUse; });
			_textureCache.erase(it);
		}
	}

	void Renderer::PruneTextureRequests()
	{
		std::unordered_set<std::string> wanted;
		for (const auto *list : {&_overlays, &_pendingDefault, &_pendingOwned})
			for (const auto &o : *list)
			{
				const auto* control=o.handle>0 ? FindInstance(o.owner,o.handle) : &o;
				if (!control || !(o.handle == 0 ? _visible && _opacity>0 : control->visible && control->opacity.value>0))
					continue;
				for (const auto &l : o.layers)
					if (!l.loaded && !l.retry.Exhausted())
					{
						if (!l.stagedTexture)
							wanted.insert(TextureKey(l.definition.texture));
						const auto &normal = NormalSource(l.definition), &material = MaterialSource(l.definition);
						if (!l.stagedNormal && !normal.empty())
							wanted.insert(TextureKey(normal));
						if (!l.stagedMaterial && !material.empty())
							wanted.insert(TextureKey(material));
						if (!l.stagedFlowMask && !l.definition.blood.flowMask.empty())
							wanted.insert(TextureKey(l.definition.blood.flowMask));
						if (!l.stagedFlow && !l.definition.blood.flowMap.empty())
							wanted.insert(TextureKey(l.definition.blood.flowMap));
					}
			}
		for (auto it = _textureRequests.begin(); it != _textureRequests.end();)
		{
			if (!wanted.contains(it->first))
			{
				_textureWorker.Retire(it->second.ticket);
				it = _textureRequests.erase(it);
			}
			else
				++it;
		}
	}

	bool Renderer::LoadTextures()
	{
		bool pending = false, any = false;
		const double now = MonotonicSeconds(), start = now;
		UploadBudget budget;
		std::unordered_set<std::string> wanted;
		// Paths are lexical; filesystem stat/read/header work happens only on worker.
		for (auto *list : {&_overlays, &_pendingDefault, &_pendingOwned})
			for (auto &overlay : *list)
			{
				const auto* control=overlay.handle>0 ? FindInstance(overlay.owner,overlay.handle) : &overlay;
				const bool visible = control && (overlay.handle == 0 ? _visible : control->visible);
				const float alpha = !control ? 0 : overlay.handle == 0 ? _opacity : control->opacity.value;
				if (!visible || alpha <= 0)
				{
					// An idle, deliberately hidden owner has no work until shown.
					// SetInstanceVisible/FadeInstanceOpacity wake preparation again.
					if (overlay.handle > 0 && control && control->reloadState == "idle" &&
						ExplicitlyHiddenTextureOwner(visible, alpha, control->opacity.target))
						continue;
					for (const auto &l : overlay.layers)
						pending |= !l.loaded && !l.retry.Exhausted();
					continue;
				}
				for (auto &layer : overlay.layers)
				{
					if (layer.loaded)
					{
						any = true;
						continue;
					}
					if (!layer.retry.Due(now))
					{
						pending |= !layer.retry.Exhausted();
						continue;
					}
					auto fail = [&](const std::string &error)
					{
						if(overlay.handle>0) {
							overlay.lastError=error;
							if(auto* active=FindInstance(overlay.owner,overlay.handle))active->lastError=error;
						}
						else _lastError=error;
						layer.retry.Failed(now);
						pending |= !layer.retry.Exhausted();
						REX::ERROR("{} (attempt {}/3; previous ready art retained)", error,
								   layer.retry.attempts);
					};
					auto load = [&](const std::string &file,
									Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> &view,
									bool dataMap = false, bool directionalAtlas = false, bool heightAtlas = false)
					{
						if (view)
							return true;
						const auto key = TextureKey(file);
						wanted.insert(key);
						auto cached = _textureCache.find(key);
						auto request = _textureRequests.find(key);
						if (request == _textureRequests.end())
						{
							const auto ticket = _textureWorker.Request(
								key, cached != _textureCache.end(),
								cached != _textureCache.end() ? cached->second.stamp
															  : std::filesystem::file_time_type{});
							if (ticket)
								_textureRequests.emplace(key, TextureRequest{ticket});
							pending = true;
							return false;
						}
						auto prepared = _textureWorker.Peek(request->second.ticket);
						if (!prepared)
						{
							pending = true;
							return false;
						}
						auto retire = [&]
						{
							prepared.reset();
							_textureWorker.Retire(request->second.ticket);
							_textureRequests.erase(request);
						};
						if (!prepared->error.empty())
						{
							fail("texture " + file + ": " + prepared->error);
							retire();
							return false;
						}
						Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> candidate;
						if (prepared->unchanged)
						{
							if (cached == _textureCache.end() || cached->second.stamp != prepared->stamp)
							{
								retire();
								pending = true;
								return false;
							}
							if(!MaterialAtlasBindingValid(cached->second.directionalAtlas,cached->second.heightAtlas,directionalAtlas,heightAtlas)) {
								fail("directional visibility atlas/definition mismatch: "+file);retire();return false;
							}
							candidate = cached->second.view;
							cached->second.lastUse = ++_textureUseSerial;
						}
						else
						{
							if(!MaterialAtlasBindingValid(prepared->info.directionalAtlas,prepared->info.heightAtlas,directionalAtlas,heightAtlas)) {
								fail("directional visibility atlas/definition mismatch: "+file);retire();return false;
							}
							if (!budget.Allows(static_cast<std::size_t>(prepared->info.gpuBytes),
											   (MonotonicSeconds() - start) * 1000))
							{
								pending = true;
								return false;
							}
							const auto incoming = static_cast<std::size_t>(prepared->info.gpuBytes);
							TrimTextureCache(incoming);
							const auto fits = [&] { return ResidentTextureBytes() + incoming <= ResidentBudgetBytes(); };
							const bool hasRoom = incoming <= ResidentBudgetBytes() &&
								ReclaimHiddenOwnedTextures(_overlays, overlay.handle, fits, [&](const RenderOverlay &victim) {
									TrimTextureCache(incoming);
									REX::INFO("texture pressure: reclaimed hidden instance {} (owner '{}') for instance {}",
										victim.handle, victim.owner, overlay.handle);
								});
							if (!hasRoom)
							{
								fail("resident texture limit (" + std::to_string(ResidentBudgetBytes() / 1048576) + " MiB): " + file);
								retire();
								return false;
							}
							const double uploadStart = MonotonicSeconds();
							const auto hr = DirectX::CreateDDSTextureFromMemory(
								_device.Get(), prepared->data.data(), prepared->data.size(), nullptr,
								&candidate);
							_lastUploadMs = (MonotonicSeconds() - uploadStart) * 1000;
							_maxUploadMs = std::max(_maxUploadMs, _lastUploadMs);
							if(_gpuProfiler.Enabled())_cpuUpload.Add(_lastUploadMs);
							budget.Used(static_cast<std::size_t>(prepared->info.gpuBytes));
							++_uploadCount;
							if (FAILED(hr))
							{
								fail("DDS GPU upload failed (" +
									 std::to_string(static_cast<unsigned long>(hr)) + "): " + file);
								retire();
								return false;
							}
							_textureBytes[candidate.Get()] =
								static_cast<std::size_t>(prepared->info.gpuBytes);
							_textureCache[key] =
								CachedTexture{candidate, prepared->stamp, ++_textureUseSerial,
											  static_cast<std::size_t>(prepared->info.gpuBytes),prepared->info.directionalAtlas,prepared->info.heightAtlas};
						}
						if (dataMap)
						{
							D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
							candidate->GetDesc(&desc);
							switch (desc.Format)
							{
							case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
							case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
							case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
							case DXGI_FORMAT_BC1_UNORM_SRGB:
							case DXGI_FORMAT_BC2_UNORM_SRGB:
							case DXGI_FORMAT_BC3_UNORM_SRGB:
							case DXGI_FORMAT_BC7_UNORM_SRGB:
								fail("linear data map must not be sRGB: " + file);
								retire();
								return false;
							default:
								break;
							}
						}
						view = candidate;
						retire();
						TrimTextureCache();
						return true;
					};
					if (!load(layer.definition.texture, layer.stagedTexture))
						continue;
					const auto &normal = NormalSource(layer.definition), &material = MaterialSource(layer.definition);
					if (!normal.empty() && !load(normal, layer.stagedNormal, true))
						continue;
					if (!material.empty() && !load(material, layer.stagedMaterial, true, layer.definition.directionalVisibility.enabled, layer.definition.directionalVisibility.heightShadow))
						continue;
					// Blood flow data is linear, never colour: no sRGB decode.
					if (!layer.definition.blood.flowMask.empty() && !load(layer.definition.blood.flowMask, layer.stagedFlowMask, true))
						continue;
					if (!layer.definition.blood.flowMap.empty() && !load(layer.definition.blood.flowMap, layer.stagedFlow, true))
						continue;
					layer.loaded = true;
					any = true;
				}
				if (overlay.handle > 0 || list == &_pendingDefault)
					if (CommitPreparedTextures(overlay.layers)) {
						overlay.active = true;
						if(overlay.reloadState=="idle")overlay.lastError.clear();
					}
			}
		bool defaultReady = true;
		for (const auto &o : _overlays)
			if (o.handle == 0)
				for (const auto &l : o.layers)
					defaultReady &= l.loaded;
		if (defaultReady) {
			bool haveDefault=false;
			for (auto &o : _overlays)if(o.handle==0) {
				haveDefault=true;
				if(CommitPreparedTextures(o.layers))o.active=true;
			}
			if(haveDefault && _defaultResourceReload){_lastError.clear();_defaultResourceReload=false;}
		}
		// Requests no longer referenced after release/replacement cannot publish
		// into another layer or hold unbounded abandoned CPU results.
		for (auto it = _textureRequests.begin(); it != _textureRequests.end();)
		{
			if (!wanted.contains(it->first))
			{
				_textureWorker.Retire(it->second.ticket);
				it = _textureRequests.erase(it);
			}
			else
				++it;
		}
		if (_hasPendingDefault)
		{
			bool ready = true, failed = false;
			for (const auto &o : _pendingDefault)
				for (const auto &l : o.layers)
				{
					ready &= l.loaded;
					failed |= l.retry.Exhausted();
				}
			if (failed)
			{
				const bool haveReadyDefault =
					std::any_of(_overlays.begin(), _overlays.end(),
								[](const auto &o) { return o.handle == 0 && o.active; });
				if (!haveReadyDefault)
				{
					// Keep a failed initial definition queryable/retryable by ReloadTextures.
					std::erase_if(_overlays, [](const auto &o) { return o.handle == 0; });
					for (auto &o : _pendingDefault)
					{
						o.active = false;
						_overlays.push_back(std::move(o));
					}
					_activePath = _pendingPath;
					SortOverlays();
				}
				_pendingDefault.clear();
				_hasPendingDefault = false;
				_pendingPath.clear();
				REX::ERROR("replacement rejected; previous ready default retained={}", haveReadyDefault);
			}
			else if (ready)
			{
				std::erase_if(_overlays, [](const auto &o) { return o.handle == 0; });
				for (auto &o : _pendingDefault)
					_overlays.push_back(std::move(o));
				_pendingDefault.clear();
				_hasPendingDefault = false;
				_activePath = std::move(_pendingPath);
				SortOverlays();
				_lastError.clear();_defaultResourceReload=false;
				REX::INFO("default replacement committed atomically");
			}
		}
		CommitInstanceReloads();
		_texturesLoaded = !pending && !_hasPendingDefault && _pendingOwned.empty();
		if (_texturesLoaded)
		{
			const auto cpu = _textureWorker.GetStats();
			REX::INFO("resources settled: resident={:.2f} MiB cpuReady={:.2f} MiB jobs={} uploads={} "
					  "last={:.3f}ms max={:.3f}ms",
					  ResidentTextureBytes() / 1048576.0, cpu.bytes / 1048576.0, cpu.jobs, _uploadCount,
					  _lastUploadMs, _maxUploadMs);
		}
		return any;
	}

	void Renderer::ResetSceneColor()
	{
		_sceneView.Reset();_sceneTexture.Reset();_sceneValid=false;
		_sceneBytes=0;_sceneWidth=_sceneHeight=0;
		_sceneFormat=_sceneViewFormat=DXGI_FORMAT_UNKNOWN;
		_sceneFailureUntil=0;_sceneFailureReason.clear();
	}

	bool Renderer::CaptureSceneColor(ID3D11RenderTargetView* target, unsigned width, unsigned height)
	{
		MetricScope timing(_gpuProfiler.Enabled()?&_cpuCopy:nullptr);
		++_sceneCaptureAttempts;
		_sceneValid=false;
		if(_sceneCopiesThisPass>=4 || MonotonicSeconds()<_sceneFailureUntil){++_sceneCaptureThrottled;return false;}
		auto fail=[&](const char* why) {
			++_sceneCaptureFailures;
			_sceneFailureUntil=MonotonicSeconds()+2;_sceneFailureReason=why;
			if(++_sceneFailures<=3) REX::WARN("glass scene capture unavailable: {}; retaining tint without refraction",why);
			return false;
		};
		Microsoft::WRL::ComPtr<ID3D11Resource> resource;target->GetResource(resource.GetAddressOf());
		Microsoft::WRL::ComPtr<ID3D11Texture2D> source;
		if(!resource || FAILED(resource.As(&source)))return fail("target is not Texture2D");
		D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);
		D3D11_RENDER_TARGET_VIEW_DESC view{};target->GetDesc(&view);
		if(desc.ArraySize!=1 || desc.MipLevels!=1 ||
			(view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D && view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2DMS))return fail("unsupported target subresources");
		if(!width || !height || width>desc.Width || height>desc.Height)return fail("invalid active scene extent");
		const bool cropped=width!=desc.Width || height!=desc.Height;
		// D3D11 resolves require identical dimensions. Do not silently sample
		// unrendered padding if a third-party MSAA target uses a subrectangle.
		if(cropped && desc.SampleDesc.Count>1)return fail("cropped MSAA scene unsupported");
		unsigned bytesPerPixel=4;
		switch(view.Format) {
		case DXGI_FORMAT_R16G16B16A16_FLOAT:bytesPerPixel=8;break;
		case DXGI_FORMAT_R11G11B10_FLOAT:case DXGI_FORMAT_R10G10B10A2_UNORM:
		case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
		case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:break;
		default:return fail("unsupported target format");
		}
		const std::uint64_t bytes=std::uint64_t(width)*height*bytesPerPixel;
		if(!desc.Width || !desc.Height || bytes>64ull*1024*1024)return fail("scene allocation exceeds 64 MiB");
		if(!_sceneTexture || _sceneWidth!=width || _sceneHeight!=height || _sceneFormat!=desc.Format || _sceneViewFormat!=view.Format) {
			ID3D11ShaderResourceView* none=nullptr;_context->PSSetShaderResources(3,1,&none);
			ResetSceneColor();TrimTextureCache(static_cast<std::size_t>(bytes));
			if(ResidentTextureBytes()+bytes>ResidentBudgetBytes())return fail("resident texture limit");
			UINT support=0;
			if(FAILED(_device->CheckFormatSupport(view.Format,&support)) || !(support&D3D11_FORMAT_SUPPORT_SHADER_SAMPLE) ||
				(desc.SampleDesc.Count>1 && !(support&D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE)))return fail("target cannot be sampled/resolved");
			auto copy=desc;copy.Width=width;copy.Height=height;copy.MipLevels=copy.ArraySize=1;copy.SampleDesc.Count=1;copy.SampleDesc.Quality=0;
			copy.Usage=D3D11_USAGE_DEFAULT;copy.BindFlags=D3D11_BIND_SHADER_RESOURCE;copy.CPUAccessFlags=copy.MiscFlags=0;
			if(FAILED(_device->CreateTexture2D(&copy,nullptr,&_sceneTexture)))return fail("CreateTexture2D");
			D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=view.Format;srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
			if(FAILED(_device->CreateShaderResourceView(_sceneTexture.Get(),&srv,&_sceneView))) {_sceneTexture.Reset();return fail("CreateShaderResourceView");}
			_sceneWidth=width;_sceneHeight=height;_sceneFormat=desc.Format;_sceneViewFormat=view.Format;_sceneBytes=static_cast<std::size_t>(bytes);
			REX::INFO("glass scene copy {}x{} textureFormat={} viewFormat={} samples={} estimated={:.2f} MiB",
				width,height,static_cast<unsigned>(desc.Format),static_cast<unsigned>(view.Format),desc.SampleDesc.Count,bytes/1048576.0);
			// Resource format is retained; the SRV uses the selected RTV's typed view.
		}
		ID3D11ShaderResourceView* none=nullptr;_context->PSSetShaderResources(3,1,&none);
		_context->OMSetRenderTargets(0,nullptr,nullptr);
		_gpuProfiler.BeginCopy(_context.Get());
		// Copy resources with identical storage formats. A typed RTV over a
		// typeless resource does not change that resource's copy compatibility.
		if(desc.SampleDesc.Count>1)
			_context->ResolveSubresource(_sceneTexture.Get(),0,source.Get(),0,view.Format);
		else {
			const D3D11_BOX region{0,0,0,width,height,1};
			_context->CopySubresourceRegion(_sceneTexture.Get(),0,0,0,0,source.Get(),0,&region);
		}
		_gpuProfiler.EndCopy(_context.Get());
		if(NVReplacementMode()==4) {
			const double now=MonotonicSeconds();
			if(now>=_sceneProbeNext) {
				_sceneProbeNext=now+5;
				LogProbeTexels(source.Get(),"engine target");
				LogProbeTexels(_sceneTexture.Get(),"private copy");
			}
		}
		_sceneValid=true;++_sceneCopiesThisPass;++_sceneCopyCount;_sceneFailureReason.clear();_sceneFailures=0;
		// An sRGB SRV decodes automatically. Plain UNORM does not; match the
		// existing target-output convention rather than guessing from storage.
		_sceneLinear = !(view.Format==DXGI_FORMAT_R8G8B8A8_UNORM || view.Format==DXGI_FORMAT_B8G8R8A8_UNORM);
		return true;
	}

	// Dedicated lens night-vision pass. Grades the world the viewer sees through
	// the lens and writes it opaque; the visor artwork is then drawn on top
	// ungraded, because the frame sits at the eye rather than behind it. Requires
	// the private scene copy, so without one nothing is submitted and the caller
	// keeps the original fullscreen contribution (fallback).
	// Diagnostic only (control file "probe"): log four texels of a texture. Used
	// for both the engine target and the private copy so "wrong resource" and
	// "copy came out black" are distinguishable.
	void Renderer::LogProbeTexels(ID3D11Texture2D* texture,const char* what)
	{
		if(!texture) {REX::INFO("nv probe: {} missing",what);return;}
		D3D11_TEXTURE2D_DESC desc{};
		texture->GetDesc(&desc);
		if(desc.Width<8 || desc.Height<8 || desc.SampleDesc.Count>1) {REX::INFO("nv probe: {} unsupported {}x{} samples={}",what,desc.Width,desc.Height,desc.SampleDesc.Count);return;}
		D3D11_TEXTURE2D_DESC stage{};
		stage.Width=stage.Height=2;stage.MipLevels=stage.ArraySize=1;stage.Format=desc.Format;
		stage.SampleDesc.Count=1;stage.Usage=D3D11_USAGE_STAGING;stage.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
		if(FAILED(_device->CreateTexture2D(&stage,nullptr,&staging))) {REX::INFO("nv probe: {} staging failed fmt {}",what,static_cast<unsigned>(desc.Format));return;}
		const D3D11_BOX box{desc.Width/2,desc.Height/2,0,desc.Width/2+2,desc.Height/2+2,1};
		_context->CopySubresourceRegion(staging.Get(),0,0,0,0,texture,0,&box);
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if(FAILED(_context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped))) {REX::INFO("nv probe: {} map failed",what);return;}
		const auto* words=static_cast<const std::uint32_t*>(mapped.pData);
		REX::INFO("nv probe: {} {}x{} fmt={} texels {:08X} {:08X} {:08X} {:08X}",what,desc.Width,desc.Height,
			static_cast<unsigned>(desc.Format),words[0],words[1],words[mapped.RowPitch/4],words[mapped.RowPitch/4+1]);
		_context->Unmap(staging.Get(),0);
	}

	// Diagnostic only (control file "probe"): copy four texels of the private
	// scene copy into a staging texture and log them raw, so "is the copy black"
	// is answerable instead of inferred.
	void Renderer::ProbeSceneCopy()
	{
		if(!_sceneTexture || _sceneFormat==DXGI_FORMAT_UNKNOWN) return;
		const double now=MonotonicSeconds();
		if(now>=0 && now<_sceneProbeNext) return;
		_sceneProbeNext=now+5;
		D3D11_TEXTURE2D_DESC desc{};
		_sceneTexture->GetDesc(&desc);
		if(desc.Width<8 || desc.Height<8) return;
		D3D11_TEXTURE2D_DESC stage{};
		stage.Width=stage.Height=2;stage.MipLevels=stage.ArraySize=1;stage.Format=desc.Format;
		stage.SampleDesc.Count=1;stage.Usage=D3D11_USAGE_STAGING;stage.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
		if(FAILED(_device->CreateTexture2D(&stage,nullptr,&staging))) {
			REX::INFO("nv probe: staging texture creation failed for format {}",static_cast<unsigned>(desc.Format));
			return;
		}
		const D3D11_BOX box{desc.Width/2,desc.Height/2,0,desc.Width/2+2,desc.Height/2+2,1};
		_context->CopySubresourceRegion(staging.Get(),0,0,0,0,_sceneTexture.Get(),0,&box);
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if(FAILED(_context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped))) {
			REX::INFO("nv probe: staging map failed");
			return;
		}
		const auto* words=static_cast<const std::uint32_t*>(mapped.pData);
		REX::INFO("nv probe: copy {}x{} format={} texels {:08X} {:08X} {:08X} {:08X} (stride {})",
			desc.Width,desc.Height,static_cast<unsigned>(desc.Format),words[0],words[1],
			words[mapped.RowPitch/4],words[mapped.RowPitch/4+1],mapped.RowPitch);
		_context->Unmap(staging.Get(),0);
	}

	void Renderer::PrepareNightVisionGlow(unsigned width,unsigned height,
		const MaterialProjection* projection,const MaterialDiagnosticControl& diagnostic,std::uint64_t diagnosticRevision,bool stockGlow)
	{
		const auto sampling=[&](const auto& overlay) {
			return diagnostic.sampleNVGlow && diagnostic.Matches(overlay.owner) &&
				(diagnostic.mode==15 || diagnostic.mode==16) && diagnostic.GlowModeFor(overlay.owner)!=NVGlowMode::Off;
		};
		for(auto& overlay:_overlays) {
			auto& field=overlay.glowField;
			if(!sampling(overlay))field.ReleaseSample();
			else {
				NightVisionGlowField::Sample sample;
				const auto result=field.PollSample(_context.Get(),MonotonicSeconds(),sample);
				if(result==NightVisionGlowField::SamplePoll::Ready && sample.revision==diagnosticRevision) {
					const auto& l=sample.regions[0];const auto& r=sample.regions[1];
					REX::INFO("NV glow numeric field: owner='{}' revision={} leftRGBA=({:.9g},{:.9g},{:.9g},{:.9g}) rightRGBA=({:.9g},{:.9g},{:.9g},{:.9g}) (linear, post-mask mip6; one-shot DO_NOT_WAIT)",
						overlay.owner,sample.revision,l[0],l[1],l[2],l[3],r[0],r[1],r[2],r[3]);
				} else if(result==NightVisionGlowField::SamplePoll::Failed)
					REX::WARN("NV glow numeric field unavailable: owner='{}' reason={}",overlay.owner,field.sampleStatus);
			}
			field.Invalidate();overlay.haloField.Invalidate();
			if(overlay.layers.empty() || !diagnostic.HalationFor(overlay.owner) || overlay.layers.front().definition.nightVisionHalation.strength<=0.f)
				overlay.haloField.Reset();
		}
		if((!stockGlow && (!_nvSubmitted || NVReplacementMode()!=0)) || !_sceneValid || !_sceneView ||
			!_glowPS || !_glowMaskPS || !_glowCB || !_nvCB || _nvState.strength<=0.f) return;
		if(!std::any_of(_overlays.begin(),_overlays.end(),[&](const auto& overlay) {
			return diagnostic.GlowModeFor(overlay.owner)!=NVGlowMode::Off &&
				std::any_of(overlay.layers.begin(),overlay.layers.end(),[&](const auto& layer) {
					return layer.definition.nightVisionGlow.strength>0.f ||
						(diagnostic.HalationFor(overlay.owner) && layer.definition.nightVisionHalation.strength>0.f);
				});
		}))return;
		// Offscreen extraction must be invisible to its caller, including early
		// failures. This restores bindings/state, not the contents of our private
		// quad CB; every artwork draw uploads its own quad before drawing.
		PipelineState saved(_context.Get());
		if(stockGlow) {
			// Extraction only. The stock output is already graded; do not
			// submit a replacement world pass or authorize suppression.
			ShaderNightVisionConstants source{};
			source.control[0]=1.f;source.control[3]=1.f;
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if(FAILED(_context->Map(_nvCB.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))return;
			std::memcpy(mapped.pData,&source,sizeof(source));_context->Unmap(_nvCB.Get(),0);
		}
		ID3D11ShaderResourceView* none=nullptr;
		_context->PSSetShaderResources(5,1,&none);
		const auto submit=[&](const QuadConstants& q) {
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if(FAILED(_context->Map(_quadCB.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))return false;
			std::memcpy(mapped.pData,&q,sizeof(q));_context->Unmap(_quadCB.Get(),0);
			_context->VSSetConstantBuffers(0,1,_quadCB.GetAddressOf());
			_context->PSSetConstantBuffers(0,1,_quadCB.GetAddressOf());
			{GpuProfiler::DrawScope timing(_gpuProfiler,_context.Get(),GpuProfiler::DrawKind::Auxiliary);_context->Draw(4,0);}return true;
		};
		const auto geometry=[&](const RenderOverlay& overlay,const RenderLayer& layer,float alpha,QuadConstants& q) {
			Microsoft::WRL::ComPtr<ID3D11Resource> resource;layer.texture->GetResource(&resource);
			Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
			if(FAILED(resource.As(&texture)))return false;
			D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
			ConfigureLayerGeometry(overlay,layer,width,height,desc.Width,desc.Height,_motionIntensity,projection,q);
			q.tint[3]=layer.definition.opacity*alpha*layer.definition.opacityTimeline.Sample(layer.timelineTime)*BloodFactor(layer);
			q.params[0]=_sceneLinear?1.f:0.f;
			return true;
		};
		for(auto& overlay:_overlays) {
			if(!CameraAllows(overlay) || diagnostic.GlowModeFor(overlay.owner)==NVGlowMode::Off)continue;
			const float alpha=overlay.handle==0?_opacity:overlay.opacity.value;
			if(!(overlay.handle==0?_visible:overlay.visible) || alpha<=0.f || !overlay.active || overlay.layers.empty())continue;
			if(!std::any_of(overlay.layers.begin(),overlay.layers.end(),[&](const auto& layer){
				return layer.definition.nightVisionGlow.strength>0.f ||
					(diagnostic.HalationFor(overlay.owner) && layer.definition.nightVisionHalation.strength>0.f);
			}))continue;
			const auto& glass=overlay.layers.front();
			if(!glass.definition.glass.enabled || !Drawable(glass) || !_glassShaderAvailable)continue;
			auto& field=overlay.glowField;
			const auto used=ResidentTextureBytes()-field.bytes;
			const auto oldStatus=std::string_view(field.status);
			const bool allocated=bool(field.texture);
			if(!field.Ensure(_device.Get(),used<ResidentBudgetBytes()?ResidentBudgetBytes()-used:0,MonotonicSeconds())) {
				if(oldStatus!=field.status)REX::WARN("NV glow field unavailable: owner='{}' reason={}",overlay.owner,field.status);
				continue;
			}
			if(!allocated)REX::INFO("NV glow field: owner='{}' GPU=128x64 RGBA16F bytes={} (pre-artwork, regional emission)",overlay.owner,field.bytes);
			QuadConstants q{};
			if(!geometry(overlay,glass,alpha,q) || q.tint[3]<=0.f)continue;
			overlay.glowSourceQuad=q;
			ShaderNightVisionGlowConstants glow{};
			glow.frame[0]=1.f/NightVisionGlowField::width;glow.frame[1]=1.f/NightVisionGlowField::height;
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if(FAILED(_context->Map(_glowCB.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))continue;
			std::memcpy(mapped.pData,&glow,sizeof(glow));_context->Unmap(_glowCB.Get(),0);
			_context->PSSetConstantBuffers(3,1,_glowCB.GetAddressOf());
			_context->PSSetConstantBuffers(2,1,_nvCB.GetAddressOf());
			_context->PSSetShaderResources(3,1,_sceneView.GetAddressOf());
			_context->PSSetShaderResources(0,1,glass.texture.GetAddressOf());
			D3D11_VIEWPORT viewport{0,0,float(NightVisionGlowField::width),float(NightVisionGlowField::height),0,1};
			_context->RSSetViewports(1,&viewport);
			_context->OMSetRenderTargets(1,field.target.GetAddressOf(),nullptr);
			const float clear[4]{};_context->ClearRenderTargetView(field.target.Get(),clear);
			_context->OMSetBlendState(nullptr,nullptr,~0u);
			_context->PSSetShader(_glowPS.Get(),nullptr,0);
			bool complete=submit(q);
			_context->OMSetBlendState(_glowMaskBlend.Get(),nullptr,~0u);
			_context->PSSetShader(_glowMaskPS.Get(),nullptr,0);
			// Remove covered world pixels before reducing. No helmet light can
			// feed back into its own source, or originate behind opaque artwork.
			for(const auto& layer:overlay.layers) {
				if(!complete)break;
				if(!OccludesNightVisionSource(layer.definition) || !layer.normalMap || !Drawable(layer))continue;
				QuadConstants mask{};
				if(!geometry(overlay,layer,alpha,mask)){complete=false;break;}
				_context->PSSetShaderResources(0,1,layer.texture.GetAddressOf());
				complete=submit(mask);
			}
			_context->OMSetRenderTargets(0,nullptr,nullptr);
			if(complete) {
				_context->GenerateMips(field.view.Get());field.valid=true;field.status="ready";
				if(!stockGlow && sampling(overlay) && _nvState.suppressed && field.SampleRevision()!=diagnosticRevision) {
					const auto resident=ResidentTextureBytes();
					const bool queued=field.QueueSample(_device.Get(),_context.Get(),resident<ResidentBudgetBytes()?ResidentBudgetBytes()-resident:0,diagnosticRevision,MonotonicSeconds());
					REX::INFO("NV glow numeric field request: owner='{}' revision={} queued={} status={}",overlay.owner,diagnosticRevision,queued,field.sampleStatus);
				}
			} else field.status="map-failed";
			// Optical source is independent of compressed regional irradiance.
			const auto& optics=glass.definition.nightVisionHalation;
			if(stockGlow || !complete || !_targetIsLinear || !_haloPS || optics.strength<=0.f ||
				!diagnostic.HalationFor(overlay.owner) || diagnostic.Matches(overlay.owner) ||
				diagnostic.GlowModeFor(overlay.owner)!=NVGlowMode::On)continue;
			auto& bright=overlay.haloField;
			const auto opticalUsed=ResidentTextureBytes()-bright.bytes;
			if(!bright.Ensure(_device.Get(),opticalUsed<ResidentBudgetBytes()?ResidentBudgetBytes()-opticalUsed:0,MonotonicSeconds()))continue;
			glow={};glow.control[0]=2.f;glow.control[2]=optics.threshold;glow.control[3]=optics.knee;
			glow.frame[0]=1.f/NightVisionHaloField::width;glow.frame[1]=1.f/NightVisionHaloField::height;
			if(FAILED(_context->Map(_glowCB.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped))){bright.status="map-failed";continue;}
			std::memcpy(mapped.pData,&glow,sizeof(glow));_context->Unmap(_glowCB.Get(),0);
			_context->PSSetConstantBuffers(3,1,_glowCB.GetAddressOf());
			_context->PSSetShaderResources(0,1,glass.texture.GetAddressOf());
			_context->OMSetRenderTargets(1,bright.target.GetAddressOf(),nullptr);_context->ClearRenderTargetView(bright.target.Get(),clear);
			viewport.Width=float(NightVisionHaloField::width);viewport.Height=float(NightVisionHaloField::height);
			_context->RSSetViewports(1,&viewport);_context->OMSetBlendState(nullptr,nullptr,~0u);
			_context->PSSetShader(_glowPS.Get(),nullptr,0);complete=submit(q);
			_context->OMSetBlendState(_glowMaskBlend.Get(),nullptr,~0u);_context->PSSetShader(_glowMaskPS.Get(),nullptr,0);
			for(const auto& layer:overlay.layers) {
				if(!complete)break;
				if(!OccludesNightVisionSource(layer.definition) || !layer.normalMap || !Drawable(layer))continue;
				QuadConstants mask{};if(!geometry(overlay,layer,alpha,mask)){complete=false;break;}
				_context->PSSetShaderResources(0,1,layer.texture.GetAddressOf());complete=submit(mask);
			}
			_context->OMSetRenderTargets(0,nullptr,nullptr);bright.valid=complete;bright.status=complete?"ready":"map-failed";
		}
	}

	void Renderer::DrawNightVisionHalation(RenderOverlay& overlay,ID3D11RenderTargetView* target,
		unsigned width,unsigned height,const MaterialDiagnosticControl& diagnostic,std::uint64_t revision)
	{
		const auto audit=[&](const char* outcome) {
			const double now=MonotonicSeconds();
			if(now>=overlay.haloAuditNext && (overlay.haloAuditRevision!=revision || std::string_view(overlay.haloAuditOutcome)!=outcome)) {
				overlay.haloAuditRevision=revision;overlay.haloAuditOutcome=outcome;overlay.haloAuditNext=now+1;
				REX::INFO("NV optical halo: owner='{}' outcome={} source={} valid={} diagnosticGain={} size=512x256 (bright-pass before reduction, no irradiance compression)",
					overlay.owner,outcome,overlay.haloField.status,overlay.haloField.valid,diagnostic.HalationGainFor(overlay.owner));
			}
		};
		if(overlay.layers.empty() || overlay.layers.front().definition.nightVisionHalation.strength<=0.f)return;
		if(!_nvSubmitted || _nvState.strength<=0.f){audit("NV-inactive");return;}
		if(!diagnostic.HalationFor(overlay.owner) || diagnostic.Matches(overlay.owner) || diagnostic.GlowModeFor(overlay.owner)!=NVGlowMode::On || NVReplacementMode()!=0){audit("diagnostic-disabled");return;}
		if(!_targetIsLinear || !_haloPS || !_haloBlend || !_glowCB){audit("unsupported-pipeline");return;}
		if(!overlay.haloField.valid){audit("source-unavailable");return;}
		const auto& config=overlay.layers.front().definition.nightVisionHalation;
		PipelineState saved(_context.Get());
		QuadConstants q{};q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;
		q.uvScale[0]=q.uvScale[1]=1;q.transform[1]=float(width)/float(height);
		q.tint[0]=q.tint[1]=q.tint[2]=q.tint[3]=1;
		ShaderNightVisionGlowConstants halo{};
		halo.control[0]=config.strength*diagnostic.HalationGainFor(overlay.owner);halo.control[1]=config.radius;
		halo.control[2]=config.threshold;halo.control[3]=config.knee;
		halo.frame[2]=q.transform[1];halo.frame[3]=_nvState.strength*overlay.cameraVisibility.Alpha();
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if(FAILED(_context->Map(_quadCB.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))return;
		std::memcpy(mapped.pData,&q,sizeof(q));_context->Unmap(_quadCB.Get(),0);
		if(FAILED(_context->Map(_glowCB.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))return;
		std::memcpy(mapped.pData,&halo,sizeof(halo));_context->Unmap(_glowCB.Get(),0);
		_context->VSSetShader(_vs.Get(),nullptr,0);
		_context->VSSetConstantBuffers(0,1,_quadCB.GetAddressOf());
		_context->PSSetConstantBuffers(0,1,_quadCB.GetAddressOf());
		_context->PSSetConstantBuffers(3,1,_glowCB.GetAddressOf());
		_context->PSSetShaderResources(5,1,overlay.haloField.view.GetAddressOf());
		_context->PSSetSamplers(0,1,_sampler.GetAddressOf());
		_context->PSSetShader(_haloPS.Get(),nullptr,0);
		D3D11_VIEWPORT viewport{0,0,float(width),float(height),0,1};
		_context->RSSetViewports(1,&viewport);
		_context->OMSetRenderTargets(1,&target,nullptr);
		_context->OMSetBlendState(_haloBlend.Get(),nullptr,~0u);
		// Draw beyond the aperture: only blurred pre-artwork bright energy can
		// reach the inner rim. Source pixels never contain helmet or HUD.
		{GpuProfiler::DrawScope timing(_gpuProfiler,_context.Get(),GpuProfiler::DrawKind::Halo);_context->Draw(4,0);}audit("submitted");
	}

	bool Renderer::DrawNightVisionPass(ID3D11RenderTargetView* target,bool referenceTone)
	{
		if(_nvConstants.control[0] <= 0.5f || !_nvCB || !_whiteSRV) return false;
		if(!_sceneValid) {
			const double now=MonotonicSeconds();
			if(now>=_nvPassLog) {
				_nvPassLog=now+5;
				REX::INFO("night vision replacement waiting: no private scene copy ({}); original NV left active",_sceneFailureReason);
			}
			return false;
		}
		QuadConstants nv{};
		nv.rect[0]=-1.f;nv.rect[1]=-1.f;nv.rect[2]=2.f;nv.rect[3]=2.f;
		nv.uvScale[0]=nv.uvScale[1]=1.f;
		nv.tint[0]=nv.tint[1]=nv.tint[2]=nv.tint[3]=1.f;
		nv.params[0]=_sceneLinear?1.f:0.f;
		nv.transform[1]=_sceneHeight ? float(_sceneWidth)/float(_sceneHeight) : 1.f; // aspect, never 0
		nv.scene[0]=_sceneWidth ? 1.f/_sceneWidth : 0.f;
		nv.scene[1]=_sceneHeight ? 1.f/_sceneHeight : 0.f;
		nv.scene[2]=1.f;
		nv.scene[3]=_sceneWidth && _sceneHeight ? float(_sceneWidth)/float(_sceneHeight) : 1.f;
		D3D11_MAPPED_SUBRESOURCE quadMapped{};
		if(FAILED(_context->Map(_quadCB.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&quadMapped))) return false;
		std::memcpy(quadMapped.pData,&nv,sizeof(nv));
		_context->Unmap(_quadCB.Get(),0);
		ShaderNightVisionConstants constants=_nvConstants;
		constants.control[1]=1.f; // explicit world-pass mode, never a FormID
		constants.grading[3]=referenceTone?1.f:0.f; // world copy only; emission source stays legacy
		// Bootstrap without double grading: the first sample was forwarded by
		// the engine. Copy it unchanged, authorize only subsequent evaluations.
		if(!_nvState.suppressed) constants.control[3]=1.f;
		D3D11_MAPPED_SUBRESOURCE nvMapped{};
		if(FAILED(_context->Map(_nvCB.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&nvMapped))) return false;
		std::memcpy(nvMapped.pData,&constants,sizeof(constants));
		_context->Unmap(_nvCB.Get(),0);
		_context->OMSetRenderTargets(1,&target,nullptr);
		ID3D11Buffer* noEnv=nullptr;
		_context->PSSetConstantBuffers(1,1,&noEnv);
		_context->VSSetConstantBuffers(0,1,_quadCB.GetAddressOf());
		_context->PSSetConstantBuffers(0,1,_quadCB.GetAddressOf());
		_context->PSSetConstantBuffers(2,1,_nvCB.GetAddressOf());
		_context->PSSetShaderResources(0,1,_whiteSRV.GetAddressOf());
		ID3D11ShaderResourceView* none=nullptr;
		_context->PSSetShaderResources(1,1,&none);
		_context->PSSetShaderResources(2,1,&none);
		_context->PSSetShaderResources(3,1,_sceneView.GetAddressOf());
		_context->PSSetShaderResources(4,1,_reflectionEnvironment.GetAddressOf());
		_context->OMSetBlendState(_blendNormal.Get(),nullptr,0xFFFFFFFF);
		if(NVReplacementMode()==4) {
			ProbeSceneCopy();
			if(_nvBindLogged++<2) {
				REX::INFO("nv bind: sceneSRV={:p} whiteSRV={:p} sceneTexture={:p} nvCB={:p} sceneFormat={} valid={}",
					static_cast<void*>(_sceneView.Get()),static_cast<void*>(_whiteSRV.Get()),
					static_cast<void*>(_sceneTexture.Get()),static_cast<void*>(_nvCB.Get()),
					static_cast<int>(_sceneViewFormat),_sceneValid);
			}
		}
		{GpuProfiler::DrawScope timing(_gpuProfiler,_context.Get(),GpuProfiler::DrawKind::Auxiliary);_context->Draw(4,0);}
		ID3D11Buffer* noNv=nullptr;
		_context->PSSetConstantBuffers(2,1,&noNv); // artwork is never graded
		const int toneState=(referenceTone?1:0)+4*static_cast<int>(constants.control[3]);
		if(_nvToneLogged!=toneState) {
			_nvToneLogged=toneState;
			REX::INFO("NV world tone: profile={} passMode={:.0f} applied={} (illumination source and adaptation timing unchanged)",
				referenceTone?"reference":"legacy",constants.control[3],referenceTone && constants.control[3]<.5f);
		}
		if(_nvPassLogged++<2) REX::INFO("night vision replacement: scene pass submitted (source {} age {:.0f} ms)",static_cast<std::uint32_t>(_nvState.sourceLocal),_nvState.age*1000.0);
		return true;
	}

	// Draws all ready layers into `target`. Shared by both draw points: the only
	// difference between them is which render target is current and whether we
	// own the whole frame or are interrupting the engine mid-frame.
	void Renderer::DrawLayers(ID3D11RenderTargetView* target, unsigned width, unsigned height, bool lateStockNV)
	{
		std::scoped_lock lock(_mutex);
		RevokeNVReplacementDrawn(); // every unsuccessful/early-exit draw fails closed
		if(_renderFaulted){_visibilityProbe.outcome="render-faulted";return;}
		MetricScope timing(_gpuProfiler.Enabled()?&_cpuDraw:nullptr);
		TickEffects(_lastDelta);
		TickMotion();
		ReloadShaderIfChanged();

		if (!target || width == 0 || height == 0) {
			_visibilityProbe.outcome="invalid-draw-target";return;
		}
		if(width!=_lastWidth || height!=_lastHeight) {ResetMotion();_lastWidth=width;_lastHeight=height;}
		D3D11_RENDER_TARGET_VIEW_DESC targetDesc{};target->GetDesc(&targetDesc);
		// SRGB RTVs expect linear shader output, just like HDR float.
		_targetIsLinear=!(targetDesc.Format==DXGI_FORMAT_R8G8B8A8_UNORM || targetDesc.Format==DXGI_FORMAT_B8G8R8A8_UNORM);
		_sceneCopiesThisPass=0;_sceneValid=false;_materialScene.Invalidate();
		if (!EnsurePipelineObjects()) {
			_visibilityProbe.outcome="pipeline-unavailable";return;
		}
		_sceneStudy.Poll(_context.Get(),GetRuntimeSettings().diagnostics);
		if(auto studyStatus=_sceneStudy.TakeStatus();!studyStatus.empty())REX::INFO("scene study: {}",studyStatus);
		if(_sceneStudy.WantsOrder() && CurrentDrawPoint()==DrawPoint::AfterUI)
			_sceneStudy.OrderStage(_context.Get(),target,0,width,height);
		_gpuProfiler.Begin(_device.Get(),_context.Get());
		GpuProfiler::Scope gpuTiming{_gpuProfiler,_context.Get()};
		if (!_texturesLoaded) {
			LoadTextures();
		}

		PipelineState saved(_context.Get());

		Microsoft::WRL::ComPtr<ID3D11InputLayout> savedLayout;
		_context->IAGetInputLayout(savedLayout.GetAddressOf());

		D3D11_PRIMITIVE_TOPOLOGY savedTopology{};
		_context->IAGetPrimitiveTopology(&savedTopology);

		Microsoft::WRL::ComPtr<ID3D11Buffer> savedVB;
		UINT savedVBStride = 0, savedVBOffset = 0;
		ID3D11Buffer* vbRaw = nullptr;
		_context->IAGetVertexBuffers(0, 1, &vbRaw, &savedVBStride, &savedVBOffset);
		if (vbRaw) {
			savedVB.Attach(vbRaw);
		}

		Microsoft::WRL::ComPtr<ID3D11Buffer> savedIB;
		DXGI_FORMAT savedIBFormat{};
		UINT savedIBOffset = 0;
		ID3D11Buffer* ibRaw = nullptr;
		_context->IAGetIndexBuffer(&ibRaw, &savedIBFormat, &savedIBOffset);
		if (ibRaw) {
			savedIB.Attach(ibRaw);
		}

		// ---- draw -------------------------------------------------------------
		_visibilityProbe.outcome="draw-bound-layers";
		DrawBoundLayers(target, width, height, lateStockNV);
		if(_gpuProfiler.Enabled())_residentMiB.Add(ResidentTextureBytes()/1048576.0);

		// RAII restores IA, dynamic linkage and all touched graphics state even
		// when a C++ exception exits the draw. SEH faults disable all owners.
		_context->IASetInputLayout(savedLayout.Get());
		_context->IASetPrimitiveTopology(savedTopology);
		ID3D11Buffer* vbRestore = savedVB.Get();
		_context->IASetVertexBuffers(0, 1, &vbRestore, &savedVBStride, &savedVBOffset);
		_context->IASetIndexBuffer(savedIB.Get(), savedIBFormat, savedIBOffset);
	}

	void Renderer::DrawBoundLayers(ID3D11RenderTargetView* target, unsigned width, unsigned height, bool lateStockNV)
	{
		// Audit only this draw's periodic sample, never a flag latched by an
		// earlier frame. Capture and GPU uploads still run on every enabled draw.
		_engineLightingAudit=false;
		const auto materialDiagnostics=_materialDiagnostics.Snapshot();
		const auto& diagnostic=materialDiagnostics.control;
		const bool diagnosticLogging=diagnostic.enabled && diagnostic.logLights;
		const bool glowDiagnosticChanged=materialDiagnostics.revision!=_materialDiagnosticRevision;
		if(glowDiagnosticChanged) {
			_materialDiagnosticRevision=materialDiagnostics.revision;
			_engineLightingLog=0;
			REX::INFO("material diagnostics: status={} enabled={} owner='{}' mode={} source={} stops={:.1f} flatNormals={} neutralAlbedo={} unoccluded={} neutralActorGain={} logLights={} directionalVisibilityOff={} sceneReflectionOff={} directSpecularOff={}",
				MaterialDiagnosticStatusName(materialDiagnostics.status),diagnostic.enabled,diagnostic.owner.data(),
				kMaterialDiagnosticModes[diagnostic.mode],kMaterialDiagnosticSources[diagnostic.source],diagnostic.exposureStops,
				diagnostic.flatNormals,diagnostic.neutralAlbedo,diagnostic.unoccluded,diagnostic.neutralActorGain,diagnostic.logLights,diagnostic.directionalVisibilityOff,diagnostic.sceneReflectionOff,diagnostic.directSpecularOff);
			REX::INFO("NV glow isolation: owner='{}' mode={} (world NV grading unchanged)",
				diagnostic.owner.data(),NVGlowModeName(diagnostic.nvGlow));
		}
#if defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
		_engineLighting=false;
		_environmentLighting={};
#endif
		// A synchronous CPU snapshot at the existing UI-entry draw point. The
		// native reader checks engine-frame consistency; this is not independent
		// certification of the world-render lighting phase.
		std::uint32_t environmentCaptureFrame{};
		if(_engineLighting) {
			{
				MetricScope timing(&_cpuLighting,_gpuProfiler.Enabled());
				CaptureEngineLightingFrame();
				_environmentLighting=ReadEngineLightingFrame();
				environmentCaptureFrame=EngineLightingFrameNumber();
			}
			const double sampleNow=MonotonicSeconds();
			++_engineLightingFrames;
			const auto& env=_environmentLighting;
			const bool fresh=env.Fresh(sampleNow,environmentCaptureFrame);
			if(fresh)++_engineLightingActive;
			if((GetRuntimeSettings().diagnostics || diagnosticLogging) && sampleNow>=_engineLightingLog) {
				_engineLightingLog=sampleNow+1;_engineLightingAudit=true;
				REX::INFO("engine lighting: {} frames={} active={} layout={} engineFrame={} capture={} age={:.3f}s camera={} outdoors={} sun={} locals={} scanned={} rejected={}",
					env.status,_engineLightingFrames,_engineLightingActive,EngineLightingLayoutReason(),env.engineFrame,environmentCaptureFrame,
					env.timestamp>0 ? sampleNow-env.timestamp : -1.,env.camera.valid,env.camera.outdoors,env.sunValid,
					env.lightCount,env.scanned,env.rejected);
				REX::INFO("engine lighting source: sunRay=({:.3f},{:.3f},{:.3f}) sunRGB=({:.3f},{:.3f},{:.3f}) eye=({:.2f},{:.2f},{:.2f}) ambient0=({:.3f},{:.3f},{:.3f},{:.3f}) ambient1=({:.3f},{:.3f},{:.3f},{:.3f}) ambient2=({:.3f},{:.3f},{:.3f},{:.3f})",
					env.sunRay[0],env.sunRay[1],env.sunRay[2],env.sunColor[0],env.sunColor[1],env.sunColor[2],
					env.eye[0],env.eye[1],env.eye[2],
					env.ambient[0][0],env.ambient[0][1],env.ambient[0][2],env.ambient[0][3],
					env.ambient[1][0],env.ambient[1][1],env.ambient[1][2],env.ambient[1][3],
					env.ambient[2][0],env.ambient[2][1],env.ambient[2][2],env.ambient[2][3]);
				REX::INFO("engine light selection: eligible={} retained={} omittedByBudget={} rejectInvalid={} rejectShape={} rejectInactive={} rejectScope={} rejectSourceFlags={} rejectNegligible={} (one candidate list; other/shadow lists not enumerated)",
					env.eligible,env.lightCount,env.eligible>=env.lightCount ? env.eligible-env.lightCount : 0,
					env.lightRejected[0],env.lightRejected[1],env.lightRejected[2],env.lightRejected[3],env.lightRejected[4],env.lightRejected[5]);
				for(unsigned i=0;i<env.lightCount;++i) {
					const auto& l=env.lights[i];
					REX::INFO("engine light {}: id={:X} pos=({:.2f},{:.2f},{:.2f}) rgb=({:.5f},{:.5f},{:.5f}) radius={:.1f} falloff=({:.3f},{:.3f},{:.3f}) spec={:.0f}",
						i,l.diagnosticID,l.position[0],l.position[1],l.position[2],l.color[0],l.color[1],l.color[2],
						l.radius,l.falloff[0],l.falloff[1],l.falloff[2],l.specular);
				}
			}
		}
		// Observe-only NV probe: reads engine state, never writes or suppresses it.
		if(_nvProbe) {
			PollNightVisionProbe();
			const auto nv=ReadNightVisionProbe();
			const double nvNow=MonotonicSeconds();
			if(nvNow>=_nvProbeLog) {
				_nvProbeLog=nvNow+1;
				_nvProbeChangeLog=nvNow+.1;
				REX::INFO("night vision probe: {}",DescribeNightVision(nv));
				_nvLastLogged=nv;
			} else if(nvNow>=_nvProbeChangeLog && NightVisionSetChanged(_nvLastLogged,nv)) {
				// Coalesce rapid strength ramps: never an unbounded per-frame log.
				_nvProbeChangeLog=nvNow+.1;
				REX::INFO("night vision probe change: {}",DescribeNightVision(nv));
				_nvLastLogged=nv;
			}
		}
		// Observe stock NV; the renderer never submits a replacement world pass.
		const double nvFrameNow=MonotonicSeconds();

		_nvSubmitted=false;
		_nvConstants={};
		// Lens transmission can follow observed NV without replacing game grading.
		const bool observeLens=GetRuntimeSettings().diagnostics && std::any_of(_overlays.begin(),_overlays.end(),[](const auto& o) {
			return std::any_of(o.layers.begin(),o.layers.end(),[](const auto& l){return l.definition.glass.neutralTintDuringNightVision;});
		});
		const bool nvObserved=(observeLens || lateStockNV) && ReadNVReplacementState(nvFrameNow,_nvState);
		const float lensTarget=lateStockNV && nvObserved ? _nvState.strength : 0.f;
		_nvLensNeutral=std::lerp(_nvLensNeutral,lensTarget,1.f-std::exp(-std::clamp(_lastDelta,0.f,.1f)/.08f));
		if(std::abs(_nvLensNeutral-lensTarget)<.001f)_nvLensNeutral=lensTarget;
		const double envNow=MonotonicSeconds();
		const float clear[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
		_context->OMSetRenderTargets(1, &target, nullptr);
		ID3D11ShaderResourceView* sunVisibility=nullptr;
		if(!lateStockNV) {
			sunVisibility=TakeOutdoorSunVisibility(_context.Get(),_environmentLighting,
				_engineLighting && CurrentDrawPoint()==DrawPoint::AfterUI &&
				_environmentLighting.Fresh(envNow,environmentCaptureFrame));
		}
		_context->PSSetShaderResources(6,1,&sunVisibility);
		_context->OMSetBlendState(nullptr, clear, 0xFFFFFFFF);

		const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f };
		_context->RSSetViewports(1, &viewport);
		_context->RSSetState(_rasterizer.Get());
		_context->OMSetDepthStencilState(_depthDisabled.Get(), 0);


		// No vertex buffer: positions come from SV_VertexID.
		_context->IASetInputLayout(nullptr);
		_context->IASetVertexBuffers(0, 0, nullptr, nullptr, nullptr);
		_context->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
		_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
#ifdef NATIVE_OVERLAYS_TESTS
		if(_testStructuredFault){_testStructuredFault=false;RaiseException(EXCEPTION_ACCESS_VIOLATION,0,0,nullptr);}
#endif

		_context->GSSetShader(nullptr, nullptr, 0);
		_context->HSSetShader(nullptr, nullptr, 0);
		_context->DSSetShader(nullptr, nullptr, 0);
		_context->VSSetShader(_vs.Get(), nullptr, 0);
		_context->PSSetShader(_ps.Get(), nullptr, 0);
		_context->PSSetSamplers(0, 1, _sampler.GetAddressOf());

		// A single clean world/viewmodel snapshot BEFORE any NV, glass or artwork.
		// Separate from the optical copy: later captures cannot feed the helmet
		// back into its own reflections. Optional projection/copy failure falls
		// back to captured directional ambient, never an old frame's image.
		if(_engineLighting && CurrentDrawPoint()==DrawPoint::AfterUI &&
			_environmentLighting.Fresh(envNow,environmentCaptureFrame) && _environmentLighting.projection.valid) {
			bool wanted=false;
			for(const auto& o:_overlays) {
				if(!CameraAllows(o) || !(o.handle==0 ? _visible : o.visible) || !o.active ||
					(o.handle==0 ? _opacity : o.opacity.value)<=0 || !o.environmentLighting.enabled ||
					o.lightOverride[0] || !MaterialSceneRequested(diagnostic,o.owner))continue;
				for(const auto& l:o.layers)wanted|=Drawable(l) && l.normalMap && l.definition.lighting && !l.definition.glass.enabled;
			}
			if(wanted) {
				const auto used=ResidentTextureBytes()-_materialScene.bytes;
				MetricScope materialCopyTiming(&_cpuCopy,_gpuProfiler.Enabled());
				_gpuProfiler.BeginCopy(_context.Get());
				const bool copied=_materialScene.Capture(_device.Get(),_context.Get(),target,used<ResidentBudgetBytes()?ResidentBudgetBytes()-used:0,width,height);
				_gpuProfiler.EndCopy(_context.Get());
				if(copied)++_materialCopyCount;else ++_materialCopyFailures;
				_context->OMSetRenderTargets(1,&target,nullptr);
			}
		}

		// The NV pass must run with our own shaders, sampler and IA state bound;
		// drawn earlier it silently used the engine's pipeline and produced black.
		// It also has to precede the artwork, and its scene copy must not depend
		// on rain: capture once per pass whenever replacement is pending.
		const bool nvConsumer=std::any_of(_overlays.begin(),_overlays.end(),[&](const auto& o) {
			return CameraAllows(o) && o.active && (o.handle==0?_visible:o.visible) &&
				(o.handle==0?_opacity:o.opacity.value)>0 && std::any_of(o.layers.begin(),o.layers.end(),[&](const auto& l){return Drawable(l)&&l.definition.glass.enabled;});
		});
		const bool stockGlow=lateStockNV && nvObserved && _nvState.strength>0.f && nvConsumer &&
			_glowPS && _glowMaskPS && _glowCB && _nvCB && std::any_of(_overlays.begin(),_overlays.end(),[&](const auto& o) {
				return CameraAllows(o) && o.active && (o.handle==0?_visible:o.visible) && (o.handle==0?_opacity:o.opacity.value)>0 &&
					diagnostic.GlowModeFor(o.owner)!=NVGlowMode::Off && std::any_of(o.layers.begin(),o.layers.end(),[&](const auto& l) {
						return Drawable(l) && l.normalMap && l.definition.nightVisionGlow.strength>0.f;
					});
			});
		// Copy the active, pre-HUD stock output before glass or frame can
		// contaminate the source. Never fall back to last frame's pixels.
		if(stockGlow) {
			CaptureSceneColor(target,width,height);
			_context->OMSetRenderTargets(1,&target,nullptr);
		}
		PrepareNightVisionGlow(width,height,
			_engineLighting && _environmentLighting.Fresh(envNow,environmentCaptureFrame)?&_environmentLighting.projection:nullptr,diagnostic,materialDiagnostics.revision,stockGlow);
		if(glowDiagnosticChanged)REX::INFO("NV glow comparison: submitted={} bootstrap={} strength={:.4f} tint=({:.4f},{:.4f},{:.4f},{:.4f}) grading=({:.4f},{:.4f},{:.4f})",
			_nvSubmitted,!_nvState.suppressed,_nvState.strength,
			_nvConstants.tint[0],_nvConstants.tint[1],_nvConstants.tint[2],_nvConstants.tint[3],
			_nvConstants.grading[0],_nvConstants.grading[1],_nvConstants.grading[2]);

		// Heartbeat so 'is it still drawing' and 'is time advancing' are both
		// answerable from the log rather than inferred from a screenshot.
		if (GetRuntimeSettings().diagnostics && _frameCount % 120 == 0) {
			REX::INFO("drawing, t={:.2f}s frames={} linear={}",
				_elapsedSeconds, _frameCount, _targetIsLinear ? 1 : 0);
			if(observeLens)REX::INFO("NV stock lens: observed={} neutral={:.3f}",nvObserved,_nvLensNeutral);
		}

		const bool reportLayout=_gpuProfiler.Enabled()&&_profileLayoutEpoch!=_gpuProfiler.epoch;
		if(reportLayout)_profileLayoutEpoch=_gpuProfiler.epoch;
		for (auto& overlay : _overlays) {
			bool visibilitySnapshotAttempted=false;
			unsigned materialOrdinal=0;
			unsigned artworkOrdinal=0;
			const float alpha = (overlay.handle == 0 ? _opacity : overlay.opacity.value)*overlay.cameraVisibility.Alpha();
			const bool visible = overlay.handle == 0 ? _visible : overlay.visible;
			if (!CameraAllows(overlay) || !visible || alpha <= 0.0f || !overlay.active) {++_visibilityProbe.hidden;continue;}
			const float* shaderParams = overlay.handle == 0 ? _shaderParams : overlay.params;
			for (const auto& layer : overlay.layers) {
				const bool ordinary=!layer.definition.glass.enabled&&layer.definition.normalMap.empty();
				const auto artworkSlot=artworkOrdinal;if(ordinary)++artworkOrdinal;
					// Lit draws are charged to their own profiling slot for one launch
					// so per-layer cost needs no restart-based bisect.
					const unsigned materialSlot=materialOrdinal;if(!ordinary)++materialOrdinal;
				if(reportLayout&&ordinary)REX::INFO("perf layer: owner='{}' artworkSlot={} texture='{}' specialized={}",overlay.owner,artworkSlot,layer.definition.texture,bool(_artworkPS));
				if (!Drawable(layer)) {
					++_visibilityProbe.unready;continue;
				}

				const auto marks=BloodMarks();
				const bool stamped=layer.definition.blood.impactStamps;
				for(unsigned markIndex=0;markIndex<(stamped?2u:1u);++markIndex) {
				const auto* impact=stamped?&marks[markIndex]:nullptr;
				if(impact && impact->Level()<=layer.definition.blood.threshold)continue;
				Microsoft::WRL::ComPtr<ID3D11Resource> resource;
				layer.texture->GetResource(resource.GetAddressOf());
				Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
				if (FAILED(resource.As(&texture))) {
					++_visibilityProbe.badTexture;continue;
				}
				D3D11_TEXTURE2D_DESC texDesc{};
				texture->GetDesc(&texDesc);

				const bool isGlass=layer.definition.glass.enabled;
				if(isGlass && !_glassShaderAvailable){++_visibilityProbe.glassSkip;continue;}
				if(layer.definition.directionalVisibility.enabled &&
					!(layer.definition.directionalVisibility.heightShadow?_heightShadowShaderAvailable:_directionalVisibilityShaderAvailable)) {
					_lastError="directional visibility requires matching interval/height shader ABI";continue;
				}
				if(isGlass && CurrentDrawPoint()!=DrawPoint::AfterUI) {
					if(!_glassStageWarning) {REX::WARN("glass compositor disabled: no verified pre-HUD anchor; refusing to filter/refract HUD");_glassStageWarning=true;}
					++_visibilityProbe.glassSkip;continue;
				}
				if(isGlass) {
					_sceneValid=false;
					if(overlay.rain.wetness*layer.definition.glass.rainStrength>.001f)CaptureSceneColor(target,width,height);
					_context->OMSetRenderTargets(1,&target,nullptr);
				}
				const bool sceneVisibility=layer.definition.sceneVisibility;
				if(sceneVisibility) {
					// Never read/filter a post-HUD surface. Missing shader support hides
					// only this optional contamination layer rather than drawing it opaque.
					if(!_sceneVisibilityShaderAvailable || CurrentDrawPoint()!=DrawPoint::AfterUI)continue;
					if(!visibilitySnapshotAttempted) {
						visibilitySnapshotAttempted=true;
						_sceneValid=false;
						CaptureSceneColor(target,width,height);
						_context->OMSetRenderTargets(1,&target,nullptr);
					}
				}
				QuadConstants constants{};
				constants.sceneVisibility[0]=sceneVisibility ? 1.f+layer.definition.sceneMinimumCoverage : 0.f;
				constants.sceneVisibility[1]=sceneVisibility && _sceneValid ? (_sceneLinear ? 2.f : 1.f) : 0.f;
				if(sceneVisibility && _sceneValid && _sceneStudy.WantsScene())
					_sceneStudy.Begin(_device.Get(),_context.Get(),_sceneTexture.Get(),_sceneViewFormat,_sceneLinear,static_cast<unsigned>(CurrentDrawPoint()));
				constants.sceneVisibility[2]=_sceneWidth ? 1.f/_sceneWidth : 0.f;
				constants.sceneVisibility[3]=_sceneHeight ? 1.f/_sceneHeight : 0.f;
				const float aspect=float(width)/float(height);
				const float fovScale=ConfigureLayerGeometry(overlay,layer,width,height,texDesc.Width,texDesc.Height,_motionIntensity,
					_engineLighting && _environmentLighting.Fresh(envNow,environmentCaptureFrame)?&_environmentLighting.projection:nullptr,constants);

				for (int channel = 0; channel < 3; ++channel)
					constants.tint[channel] = layer.definition.lighting ? _ambient[channel].value *
						(sceneVisibility ? 1.f : overlay.environmentLighting.gain) : 1.0f;
				constants.tint[3] = layer.definition.opacity * alpha * layer.definition.opacityTimeline.Sample(layer.timelineTime) *
					(impact?impact->Level()*layer.definition.blood.maxOpacity*.5f:BloodFactor(layer));
			constants.params[0] = _targetIsLinear ? 1.0f : 0.0f;
			constants.params[1] = sceneVisibility && _sceneShadowAttenuationAvailable ? layer.definition.sceneShadowAttenuation : _elapsedSeconds;
				constants.params[2] = layer.definition.scriptTint ? 1.0f : 0.0f;
				for (int slot = 0; slot < 4; ++slot) {
					constants.scriptParams[slot] = shaderParams[slot];
				}
			constants.surface[0] = layer.normalMap ? 1.0f : 0.0f;
			constants.surface[1] = layer.definition.normalStrength;
			constants.surface[2] = layer.definition.roughness;
			constants.surface[3] = layer.materialMap ? 1.0f : 0.0f;
			constants.breathing[0] = overlay.breath.film;
			constants.breathing[1] = layer.definition.breathMaxOpacity;
			constants.breathing[2] = layer.definition.breath ? 1.0f : 0.0f;
			constants.breathing[3] = overlay.breath.phase;
			for (int channel = 0; channel < 3; ++channel) {
				constants.keyDirection[channel] = overlay.definition.interiorLighting.lights[0].direction[channel];
				constants.fillDirection[channel] = overlay.definition.interiorLighting.lights[1].direction[channel];
				constants.keyColor[channel] = overlay.interiorLighting.lights[0].value[channel];
				constants.fillColor[channel] = overlay.interiorLighting.lights[1].value[channel];
				constants.interiorAmbient[channel] = overlay.interiorLighting.ambient.value[channel];
			}
			// Normal/material layers only; glass/breath/alpha policy is untouched.
			constants.glass[0]=isGlass ? 1.f : 0.f;

			// The default material contract follows storage: R, RG or RGBA.
			// BC4/BC5 have no metallic/AO channels; never interpret their missing
			// B as occlusion. No preset opt-in or extra resource bindings.
			unsigned materialLayout=0;
			if(layer.materialMap) {
				D3D11_SHADER_RESOURCE_VIEW_DESC materialDesc{};
				layer.materialMap->GetDesc(&materialDesc);
				materialLayout=MaterialChannelLayout(static_cast<unsigned>(materialDesc.Format));
			}
			const bool specularAuthored=materialLayout!=0;
			constants.params[3]=static_cast<float>(materialLayout);
			ConfigureDirectionalVisibility(constants,layer.definition.directionalVisibility);
			// A fresh engine ambient replaces the definition's fallback ambient.
			// Powered key/fill and explicit ambient overrides retain priority.
			// Carry manual RGB independently from the actor fallback scalar;
			// shader-side selection also handles failed/unbound b1 uploads.
			ShaderEnvironmentConstants envConstants{};
			bool environmentApplied=false;
			if(_engineLighting && overlay.environmentLighting.enabled && !overlay.lightOverride[0] &&
				layer.definition.lighting && !isGlass && layer.normalMap) {
				environmentApplied=BuildEnvironmentConstants(_environmentLighting,envNow,environmentCaptureFrame,
					_engineAmbientGain,specularAuthored,envConstants);
				if(environmentApplied && sunVisibility && envConstants.control[2]>.5f)envConstants.sunColor[3]=2.f; // center + left/right
			}
			const float manualGain[3]{_ambient[0].value,_ambient[1].value,_ambient[2].value};
			ConfigureMaterialLighting(constants,manualGain,overlay.ambientOverride);
			const bool diagnosticLayer=!isGlass && layer.normalMap && diagnostic.Matches(overlay.owner);
			if(diagnosticLayer)ApplyMaterialDiagnosticConstants(diagnostic,overlay.owner,manualGain,constants,envConstants);
			if(_engineLightingAudit && diagnosticLayer && diagnosticLogging) {
				float engineFront[3]{};
				for(unsigned ch=0;ch<3;++ch) {
					float encoded=envConstants.ambient[ch][3];
					for(unsigned axis=0;axis<3;++axis)encoded+=envConstants.ambient[ch][axis]*envConstants.viewToWorld[2][axis];
					engineFront[ch]=std::pow(std::max(encoded,0.f),2.2f)*envConstants.ambientGain[0];
				}
				REX::INFO("material input audit: owner='{}' texture='{}' mode={} source={} targetLinear={} viewport={}x{} actorGain={:.6f} manualGain=({:.5f},{:.5f},{:.5f}) appliedGain=({:.6f},{:.6f},{:.6f}) authoredAmbient=({:.6f},{:.6f},{:.6f}) capturedAmbientFrontBeforeGain=({:.6f},{:.6f},{:.6f}) capturedAmbientFrontAfterManualGain=({:.8f},{:.8f},{:.8f})",
					overlay.owner,layer.definition.texture,kMaterialDiagnosticModes[diagnostic.mode],kMaterialDiagnosticSources[diagnostic.source],_targetIsLinear,width,height,
					overlay.environmentLighting.gain,manualGain[0],manualGain[1],manualGain[2],constants.tint[0],constants.tint[1],constants.tint[2],
					constants.interiorAmbient[0]*constants.tint[0],constants.interiorAmbient[1]*constants.tint[1],constants.interiorAmbient[2]*constants.tint[2],
					engineFront[0],engineFront[1],engineFront[2],engineFront[0]*manualGain[0],engineFront[1]*manualGain[1],engineFront[2]*manualGain[2]);
				for(unsigned li=0;li<static_cast<unsigned>(envConstants.control[1]);++li) {
					const auto& p=envConstants.lightPosition[li];
					const float distance=std::sqrt(p[0]*p[0]+p[1]*p[1]+p[2]*p[2]);
					const bool box=envConstants.lightFalloff[li][3]>.5f;
					const float attenuation=box ? 1.f : EnvironmentFalloff(distance,p[3],LightVector{envConstants.lightFalloff[li][0],envConstants.lightFalloff[li][1],envConstants.lightFalloff[li][2]});
					const float inv=distance>1e-4f ? 1.f/distance : 0.f;
					REX::INFO("material local {}: id={:X} towardView=({:.5f},{:.5f},{:.5f}) distance={:.2f} attenuation={:.6f} irradianceProxy=({:.6f},{:.6f},{:.6f}) NfrontDotL={:.5f} kind={} (probe, not sampled pixel/engine shadow visibility)",
						li,_environmentLighting.lights[li].diagnosticID,p[0]*inv,p[1]*inv,p[2]*inv,distance,attenuation,
						envConstants.lightColor[li][0]*attenuation,envConstants.lightColor[li][1]*attenuation,envConstants.lightColor[li][2]*attenuation,std::max(p[2]*inv,0.f),box ? "box-eye-weighted" : "point");
				}
			}
			const bool startupMaterialAudit=!isGlass && layer.normalMap && _loggedMaterialDraws<4;
			if((_engineLightingAudit || startupMaterialAudit) && layer.definition.lighting && layer.normalMap) {
				D3D11_SHADER_RESOURCE_VIEW_DESC materialDesc{};
				if(layer.materialMap)layer.materialMap->GetDesc(&materialDesc);
				REX::INFO("engine material audit: instance={} applied={} sample={} materialFmt={} ambientGain={:.3f} lights={:.0f} sun={:.0f} specularFromMap={:.0f} row0=({:.3f},{:.3f},{:.3f},{:.3f}) row1=({:.3f},{:.3f},{:.3f},{:.3f}) row2=({:.3f},{:.3f},{:.3f},{:.3f}) sunDir=({:.3f},{:.3f},{:.3f}) sunRGB=({:.3f},{:.3f},{:.3f})",
					overlay.handle,environmentApplied,_environmentLighting.status,
					layer.materialMap ? static_cast<int>(materialDesc.Format) : -1,
					envConstants.ambientGain[0],envConstants.control[1],envConstants.control[2],envConstants.control[3],
					envConstants.ambient[0][0],envConstants.ambient[0][1],envConstants.ambient[0][2],envConstants.ambient[0][3],
					envConstants.ambient[1][0],envConstants.ambient[1][1],envConstants.ambient[1][2],envConstants.ambient[1][3],
					envConstants.ambient[2][0],envConstants.ambient[2][1],envConstants.ambient[2][2],envConstants.ambient[2][3],
					envConstants.sunDirection[0],envConstants.sunDirection[1],envConstants.sunDirection[2],
					envConstants.sunColor[0],envConstants.sunColor[1],envConstants.sunColor[2]);
				if(startupMaterialAudit) {
					REX::INFO("material response v2: texture='{}' layout={} RGBA=roughness/specular/metallic/ambient-visibility normalStrength={:.2f} ambient=({:.3f},{:.3f},{:.3f}) gain=({:.3f},{:.3f},{:.3f}) key=({:.3f},{:.3f},{:.3f}) fill=({:.3f},{:.3f},{:.3f})",
						layer.definition.texture,materialLayout,constants.surface[1],
						constants.interiorAmbient[0],constants.interiorAmbient[1],constants.interiorAmbient[2],
						constants.tint[0],constants.tint[1],constants.tint[2],
						constants.keyColor[0],constants.keyColor[1],constants.keyColor[2],
						constants.fillColor[0],constants.fillColor[1],constants.fillColor[2]);
					++_loggedMaterialDraws;
				}
			}
			const bool directionalApplied=_directionalPoc && !_engineLighting && overlay.environmentLighting.enabled &&
				!overlay.lightOverride[0] && layer.definition.lighting && ApplyDirectionalLight(constants,_directionalInput);
			if(_directionalAudit && layer.definition.lighting && layer.normalMap) {
				D3D11_SHADER_RESOURCE_VIEW_DESC normalDesc{},materialDesc{};
				layer.normalMap->GetDesc(&normalDesc);
				if(layer.materialMap)layer.materialMap->GetDesc(&materialDesc);
				REX::INFO("directional material audit: instance={} definition='{}' normal='{}' fmt={} material='{}' fmt={} applied={} auto={} manualKey={} strength={:.3f} key=({:.3f},{:.3f},{:.3f}) color=({:.3f},{:.3f},{:.3f}) ambient=({:.3f},{:.3f},{:.3f}) gain=({:.3f},{:.3f},{:.3f})",
					overlay.handle,overlay.definition.sourcePath,layer.definition.normalMap,static_cast<int>(normalDesc.Format),
					layer.definition.materialMap,static_cast<int>(materialDesc.Format),directionalApplied,overlay.environmentLighting.enabled,overlay.lightOverride[0],constants.surface[1],
					constants.keyDirection[0],constants.keyDirection[1],constants.keyDirection[2],
					constants.keyColor[0],constants.keyColor[1],constants.keyColor[2],
					constants.interiorAmbient[0],constants.interiorAmbient[1],constants.interiorAmbient[2],
					constants.tint[0],constants.tint[1],constants.tint[2]);
			}
			constants.timing[0] = _elapsedSeconds;
			constants.timing[1] = static_cast<float>(_frameCount);
			constants.timing[2] = alpha;
			constants.timing[3] = overlay.handle == 0 ? static_cast<float>(_effectIndex) : 0.0f;

				constants.glass[0]=isGlass ? 1.f : 0.f;
				constants.glass[1]=layer.definition.glass.tintStrength *
					(layer.definition.glass.neutralTintDuringNightVision ? 1.f-_nvLensNeutral : 1.f);
				constants.glass[2]=overlay.rain.wetness*layer.definition.glass.rainStrength;
				constants.glass[3]=layer.definition.glass.refractionPixels;
				constants.scene[0]=_sceneWidth ? 1.f/_sceneWidth : 0;
				constants.scene[1]=_sceneHeight ? 1.f/_sceneHeight : 0;
				constants.scene[2]=isGlass && _sceneValid ? 1.f : 0.f;
				constants.scene[3]=float(texDesc.Width)/texDesc.Height;
				constants.wet[0]=overlay.rain.clock;constants.wet[1]=overlay.rain.rate;
				constants.wet[2]=overlay.environmentLighting.gain;
				constants.wet[3]=0.f;
				// Normal-lit wet/glass/scene components have a separate internal
				// contract; ordinary glass retains the exact rain ABI above.
				ConfigureMaterialLighting(constants,manualGain,overlay.ambientOverride);
				if(!isGlass) {
					ConfigureBloodFlow(layer.definition,impact?impact->Level()*layer.definition.blood.maxOpacity:BloodFactor(layer),bool(layer.flowMap),constants,bool(layer.flowMask));
					if(layer.definition.blood.enabled && layer.definition.blood.varyPlacement)overlay.bloodAppearance.Apply(constants);
					if(impact)impact->Apply(constants);
				}
				// Integer part remains the legacy script-ambient override flag.
				if(!isGlass && layer.normalMap && layer.definition.lighting)
					constants.interiorAmbient[3]+=layer.definition.minimumAmbient;
				if(_engineLighting && _environmentLighting.Fresh(envNow,environmentCaptureFrame))
					ConfigureMaterialView(constants,_environmentLighting.projection);
				if(environmentApplied && _materialScene.valid &&
					MaterialSceneRequested(diagnostic,overlay.owner))
					ConfigureMaterialScene(constants,_environmentLighting.projection,
						_materialScene.width,_materialScene.height,_materialScene.linear);
				if((startupMaterialAudit || (_engineLightingAudit && diagnosticLayer && diagnosticLogging)) && !isGlass && layer.normalMap)
					REX::INFO("material world lighting: captured={} ambientOverride={} actorFallbackGain={:.6f} manual=({:.4f},{:.4f},{:.4f}) scene={} projection={} scale=({:.5f},{:.5f}) bias=({:.5f},{:.5f}) copy={} bytes={}",
						environmentApplied,overlay.ambientOverride,overlay.environmentLighting.gain,
						manualGain[0],manualGain[1],manualGain[2],constants.scene[2]>0,
						_environmentLighting.projection.valid,constants.glass[1],constants.glass[2],constants.glass[3],constants.scene[3],
						_materialScene.status,_materialScene.bytes);
				if(startupMaterialAudit && layer.definition.directionalVisibility.enabled)
					REX::INFO("directional visibility: material=t2 scene=t3 retained parameters=({:.4f},{:.4f},{:.4f},{:.4f}) layout={:.0f}",
						constants.keyDirection[3],constants.fillDirection[3],constants.keyColor[3],constants.fillColor[3],constants.params[3]);
				if(startupMaterialAudit && !isGlass && layer.normalMap)
					REX::INFO("material view projection: perspective={} fovReference={:.3f} fovScale={:.6f}",
						constants.wet[3]>1.5f,overlay.definition.referenceHorizontalFov,fovScale);

				D3D11_MAPPED_SUBRESOURCE mapped{};
				if (FAILED(_context->Map(_quadCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
					++_visibilityProbe.mapFailed;continue;
				}
				std::memcpy(mapped.pData, &constants, sizeof(constants));
				_context->Unmap(_quadCB.Get(), 0);

				_context->VSSetConstantBuffers(0, 1, _quadCB.GetAddressOf());
				_context->PSSetConstantBuffers(0, 1, _quadCB.GetAddressOf());
				// NV grades the world behind the visor, never the near-eye
				// artwork. Glass can filter/refract the already graded world;
				// helmet, frame, grime and condensation retain their own shading.
				ID3D11Buffer* noNv=nullptr;
				_context->PSSetConstantBuffers(2,1,&noNv);
				ID3D11Buffer* glowBuffer=nullptr;
				ID3D11ShaderResourceView* emission=nullptr;
				const auto glowMode=diagnostic.GlowModeFor(overlay.owner);
				const bool sourceView=diagnosticLayer && diagnostic.mode==15;
				if((glowMode==NVGlowMode::On || (glowMode==NVGlowMode::SourceOnly && sourceView)) && (_nvSubmitted || stockGlow) &&
					overlay.glowField.valid && _glowCB && layer.definition.nightVisionGlow.strength>0.f) {
					const auto& config=layer.definition.nightVisionGlow;
					ShaderNightVisionGlowConstants glow{};
					glow.control[0]=1.f;glow.control[1]=glowMode==NVGlowMode::On ? config.strength : 0.f;
					glow.control[2]=config.radius;glow.control[3]=config.specular;
					for(unsigned j=0;j<2;++j) {
						const auto uv=GlowSourceScreenUV(overlay.glowSourceQuad,config.sourceCenters[j]);
						glow.emitters[j][0]=uv[0];glow.emitters[j][1]=uv[1];glow.emitters[j][2]=.12f;
					}
					glow.frame[2]=aspect;glow.frame[3]=_nvState.strength;
					D3D11_MAPPED_SUBRESOURCE gm{};
					if(SUCCEEDED(_context->Map(_glowCB.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&gm))) {
						std::memcpy(gm.pData,&glow,sizeof(glow));_context->Unmap(_glowCB.Get(),0);
						glowBuffer=_glowCB.Get();emission=overlay.glowField.view.Get();
						if(stockGlow && !_lateStockGlowLogged) {
							_lateStockGlowLogged=true;
							REX::INFO("stock NV visor glow: graded output -> material owner='{}' layer='{}' strength={:.3f}",
								overlay.owner,layer.definition.texture,config.strength);
						}
					}
				}
				_context->PSSetConstantBuffers(3,1,&glowBuffer);
				_context->PSSetShaderResources(5,1,&emission);
				if(glowDiagnosticChanged && layer.definition.nightVisionGlow.strength>0.f)
					REX::INFO("NV glow receiver: owner='{}' texture='{}' mode={} field={} b3={} t5={} strength={:.3f}",
						overlay.owner,layer.definition.texture,NVGlowModeName(diagnostic.GlowModeFor(overlay.owner)),
						overlay.glowField.valid,glowBuffer!=nullptr,emission!=nullptr,layer.definition.nightVisionGlow.strength);
				if(_engineLighting || diagnosticLayer) {
					// Keep debug views available without a fresh engine capture.
					// Clear stale world lights, then reapply only diagnostic fields.
					if(!environmentApplied) {
						envConstants={};
						if(diagnosticLayer)ApplyMaterialDiagnosticConstants(diagnostic,overlay.owner,manualGain,constants,envConstants);
					}
					D3D11_MAPPED_SUBRESOURCE envMapped{};
					if(SUCCEEDED(_context->Map(_envCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &envMapped))) {
						std::memcpy(envMapped.pData,&envConstants,sizeof(envConstants));
						_context->Unmap(_envCB.Get(), 0);
						_context->PSSetConstantBuffers(1, 1, _envCB.GetAddressOf());
					} else {
						ID3D11Buffer* none=nullptr;
						_context->PSSetConstantBuffers(1, 1, &none);
					}
				} else {
					ID3D11Buffer* none=nullptr;
					_context->PSSetConstantBuffers(1, 1, &none);
				}
				_context->PSSetShaderResources(0, 1, layer.texture.GetAddressOf());
				ID3D11ShaderResourceView* normalOrWet=layer.definition.blood.enabled && layer.definition.blood.flow ? layer.flowMask.Get() : layer.normalMap.Get();
				_context->PSSetShaderResources(1, 1, &normalOrWet);
				_context->PSSetShaderResources(2, 1, layer.materialMap.GetAddressOf());
				ID3D11ShaderResourceView* sceneView=(isGlass || sceneVisibility) && _sceneValid ? _sceneView.Get() :
					(!isGlass && constants.scene[2]>.5f ? _materialScene.view.Get() : nullptr);
				// A blood layer owns t3 for its authored flow data; the slot is
				// otherwise the scene copy, which ordinary artwork never samples.
				if(!isGlass && layer.flowMap) sceneView=layer.flowMap.Get();
				_context->PSSetShaderResources(3,1,&sceneView);
				_context->PSSetShaderResources(4,1,_reflectionEnvironment.GetAddressOf());

				ID3D11BlendState* blend = isGlass && !_sceneValid ? _blendFilter.Get() :
					(layer.definition.blend == Blend::Additive ? _blendAdditive.Get() : _blendNormal.Get());
				_context->OMSetBlendState(blend, clear, 0xFFFFFFFF);

				if (_loggedDraws < 3) {
					REX::INFO("draw '{}' rect=({:.2f},{:.2f},{:.2f},{:.2f}) alpha={:.2f} tex={}x{}",
						layer.definition.texture,
						constants.rect[0], constants.rect[1], constants.rect[2], constants.rect[3],
						constants.tint[3], texDesc.Width, texDesc.Height);
					++_loggedDraws;
				}

				_visibilityProbe.Layer(_context.Get(),overlay.handle,layer.definition.texture.c_str(),constants.rect,constants.tint[3]);
				_context->PSSetShader(ordinary&&_artworkPS?_artworkPS.Get():_ps.Get(),nullptr,0);
				// Charge each lit draw to its own slot when we have one, so a
			// single launch reveals which layer dominates. More lit layers than
					// slots fall back to the shared Material bucket.
					auto kind=isGlass?GpuProfiler::DrawKind::Glass:layer.normalMap?GpuProfiler::DrawKind::Material:
						artworkSlot<3?static_cast<GpuProfiler::DrawKind>(5+artworkSlot):GpuProfiler::DrawKind::Artwork;
					if(kind==GpuProfiler::DrawKind::Material && materialSlot<6u)
						kind=static_cast<GpuProfiler::DrawKind>(static_cast<unsigned>(GpuProfiler::DrawKind::Material0)+materialSlot);
				{GpuProfiler::DrawScope timing(_gpuProfiler,_context.Get(),kind);_context->Draw(4,0);}
				if(sceneVisibility)_sceneStudy.Layer(_device.Get(),_context.Get(),overlay.owner+":"+std::to_string(overlay.handle),layer.definition.texture,&constants,sizeof(constants));
				} // bounded impact stamps (ordinary artwork draws once)
			}
		}
		// Only now may the source contribution be withheld: this pass actually
		// submitted lens NV, so NV is replaced rather than merely removed.
		_sceneStudy.End();
	}

	bool Renderer::ShowFile(const std::string& path)
	{
		std::uint64_t generation, serial;
		{std::scoped_lock lock(_mutex);generation=_sessionGeneration;serial=++_defaultRequestSerial;}
		OverlayDefinition definition;
		std::string error;
		const bool parsed=ReadDefinitionFile(path,definition,error);
		std::scoped_lock lock(_mutex);
		if(generation!=_sessionGeneration || serial!=_defaultRequestSerial)return false;
		if (!parsed) {
			_lastError = "definition " + path + ": " + error;
			REX::ERROR("ShowFile: {}", _lastError);
			return false;
		}

		std::vector<OverlayDefinition> one;
		one.push_back(std::move(definition));
		SetOverlays(std::move(one));
		_pendingPath = std::filesystem::path(path).lexically_normal().generic_string();
		_visible = true;
		REX::INFO("ShowFile: '{}'", path);
		return true;
	}

	bool Renderer::HasDrawableLayers() const
	{
		if(_renderFaulted)return false;
		for (const auto* list : {&_overlays,&_pendingDefault}) for (const auto& overlay : *list) {
			if (CameraAllows(overlay) && (overlay.handle == 0 ? (_visible && _opacity > 0.0f) :
				(overlay.visible && overlay.opacity.value > 0.0f))) return true;
		}
		return false;
	}

	bool Renderer::IsShown() const noexcept
	{
		std::scoped_lock lock(_mutex);
		return !_renderFaulted && _visible && _opacity > 0.0f && GetActiveLayerCount() > 0;
	}

	RenderOverlay* Renderer::FindInstance(const std::string& owner, std::int32_t handle)
	{
		if (owner.empty() || handle <= 0) return nullptr;
		for (auto& overlay : _overlays)
			if (overlay.handle == handle && overlay.owner == owner) return &overlay;
		return nullptr;
	}

	std::int32_t Renderer::CreateInstance(const std::string& owner, const std::string& path)
	{
		if(owner.empty() || owner.size()>128 || std::any_of(owner.begin(),owner.end(),[](unsigned char c){return c<32;}))return 0;
		auto available=[&] {return !_renderFaulted && _nextInstance<INT32_MAX && std::count_if(_overlays.begin(),_overlays.end(),[](const auto& o){return o.handle>0;})<16;};
		std::uint64_t generation;
		{std::scoped_lock lock(_mutex);if(!available())return 0;generation=_instanceGeneration;}
		OverlayDefinition definition;
		std::string error;
		const bool parsed=ReadDefinitionFile(path,definition,error);
		std::scoped_lock lock(_mutex);
		if(generation!=_instanceGeneration || !available())return 0;
		if (!parsed) {
			_lastError = error;
			REX::ERROR("CreateInstance owner '{}': {}", owner, error);
			return 0;
		}
		auto overlay = StageOverlay(std::move(definition));
		overlay.owner = owner;
		overlay.visible = false; // Configure params/opacity before showing.
		overlay.handle = _nextInstance++;
		const auto handle = overlay.handle;
		_overlays.push_back(std::move(overlay));
		SortOverlays();
		_texturesLoaded = false;
		REX::INFO("instance {} created for '{}' from '{}'", handle, owner, path);
		return handle;
	}

	bool Renderer::ReleaseInstance(const std::string& owner, std::int32_t handle)
	{
		std::scoped_lock lock(_mutex);
		if (!FindInstance(owner, handle)) return false;
		_definitionWorker.Retire(FindInstance(owner,handle)->definitionTicket);
		std::erase_if(_pendingOwned,[handle](const auto& o){return o.handle==handle;});
		std::erase_if(_overlays, [handle](const auto& o) { return o.handle == handle; });
		PruneTextureRequests();
		ResidentTextureBytes();
		return true;
	}

	bool Renderer::RestartInstanceTimeline(const std::string& owner, std::int32_t handle, int layer)
	{
		std::scoped_lock lock(_mutex);
		auto* instance = FindInstance(owner, handle);
		if (!instance || layer < 0 || static_cast<std::size_t>(layer) >= instance->layers.size()) return false;
		instance->layers[layer].timelineTime = 0.0f;
		return true;
	}

	void Renderer::ResetInstances()
	{
		std::scoped_lock lock(_mutex);
		++_instanceGeneration;
		_definitionWorker.CancelAll();_pendingOwned.clear();
		std::erase_if(_overlays, [](const auto& o) { return o.handle > 0; });
		PruneTextureRequests();
		_lightCaptureUntil = _lightCaptureNextLog = 0;
		_directionalPoc=_directionalAudit=false;_directionalPoll=_directionalLog=0;_directionalInput={};
		_engineLighting=_engineLightingAudit=false;_engineLightingPoll=_engineLightingLog=0;
		_nvProbe=false;_nvProbePoll=_nvProbeLog=0;_nvLastLogged={};EnableNightVisionProbe(false);
		_engineLightingFrames=_engineLightingActive=0;_environmentLighting={};
		ResetEngineLightingCapture();
		ResetOutdoorSunVisibility();
		// Do not reuse handles: saved/stale handles must not address a new object.
	}

	bool Renderer::SetInstanceIntent(const std::string& owner, std::int32_t handle, const std::string& key, bool value)
	{
		std::scoped_lock lock(_mutex);
		auto* instance = FindInstance(owner, handle);
		if (!instance) return false;
		// Built-in keys are framework policy, declared keys are mod policy.
		if (key == "hidden") {
			if (instance->intentHidden == value) return true;
			instance->intentHidden = value;
			REX::INFO("intent {}.{} hidden={}", owner, handle, value);
			return true;
		}
		if (key == "worn") {
			instance->wornSatisfied = value;
			return true;
		}
		const auto declared = instance->definition.intentKeys.find(key);
		if (declared == instance->definition.intentKeys.end() || declared->second.type != IntentKey::Type::Boolean)
			return false;
		instance->intents[key] = value ? 1.0f : 0.0f;
		return true;
	}

	bool Renderer::SetInstanceNumber(const std::string& owner, std::int32_t handle, const std::string& key, float value)
	{
		if (!std::isfinite(value)) return false;
		std::scoped_lock lock(_mutex);
		auto* instance = FindInstance(owner, handle);
		if (!instance) return false;
		const auto declared = instance->definition.intentKeys.find(key);
		if (declared == instance->definition.intentKeys.end() || declared->second.type != IntentKey::Type::Number)
			return false;
		if (value < declared->second.minimum || value > declared->second.maximum) {
			REX::WARN("intent {}.{} = {} outside declared range {}..{}", owner, handle, value,
				declared->second.minimum, declared->second.maximum);
			return false;
		}
		instance->intents[key] = value;
		return true;
	}

	bool Renderer::ClearInstanceIntent(const std::string& owner, std::int32_t handle, const std::string& key)
	{
		std::scoped_lock lock(_mutex);
		auto* instance = FindInstance(owner, handle);
		if (!instance) return false;
		if (key == "hidden") { instance->intentHidden = false; return true; }
		// Clearing must return to the same fail-closed default staging uses, not to
		// "visible": a definition that declares a wearable stays hidden until a
		// script reports the equipment state again.
		if (key == "worn") { instance->wornSatisfied = instance->definition.when.wornSlots.empty(); return true; }
		return instance->intents.erase(key) != 0;
	}

	bool Renderer::SetInstanceVisible(const std::string& owner, std::int32_t handle, bool value)
	{
		std::scoped_lock lock(_mutex);
		auto* instance = FindInstance(owner, handle);
		if (!instance) return false;
		instance->visible = value;
		if (value) _texturesLoaded=false;
		else { instance->motion.Reset();instance->locomotion.Reset();for(auto& [name,m]:instance->groupMotion)m.Reset();PruneTextureRequests(); }
		return true;
	}

	bool Renderer::FadeInstanceOpacity(const std::string& owner, std::int32_t handle, float target, float seconds)
	{
		std::scoped_lock lock(_mutex);
		auto* instance = FindInstance(owner, handle);
		if (!instance) return false;
		instance->opacity.FadeTo(target, seconds);
		_texturesLoaded=false;
		if(instance->opacity.value<=0)PruneTextureRequests();
		return true;
	}

	bool Renderer::SetInstanceParam(const std::string& owner, std::int32_t handle, int slot, float value)
	{
		std::scoped_lock lock(_mutex);
		auto* instance = FindInstance(owner, handle);
		if (!instance || slot < 0 || slot >= 4 || !std::isfinite(value)) return false;
		instance->params[slot] = value;
		return true;
	}

	std::string Renderer::GetInstanceState(const std::string& owner, std::int32_t handle) const
	{
		std::scoped_lock lock(_mutex);
		if (handle <= 0 || owner.empty()) return "invalid";
		for (const auto& overlay : _overlays) {
			if (overlay.handle != handle || overlay.owner != owner) continue;
			int ready = 0, failed = 0;
			for (const auto& layer : overlay.layers) {
				if (layer.loaded) ++ready;
				else if (layer.retry.Exhausted()) ++failed;
			}
			if (ready == static_cast<int>(overlay.layers.size())) return "ready";
			if (ready + failed < static_cast<int>(overlay.layers.size())) return "loading";
			return ready > 0 ? "partial" : "failed";
		}
		return "invalid";
	}

	bool Renderer::ShowOverlay(const std::string& path)
	{
		return ShowFile(path);
	}

	void Renderer::ReloadTextures(bool preserveReady)
	{
		std::scoped_lock lock(_mutex);
		_pipelineRetry.Reset();
		_textureWorker.CancelAll();
		_textureRequests.clear();
		_textureCache.clear();
		_defaultResourceReload=_hasPendingDefault || std::any_of(_overlays.begin(),_overlays.end(),[](const auto& o){return o.handle==0;});
		_lastError.clear();
		for (auto *list : {&_overlays, &_pendingDefault, &_pendingOwned})
			for (auto &overlay : *list)
			{
				if(overlay.reloadState!="failed")overlay.lastError.clear();
				for (auto &layer : overlay.layers)
				{
					if (!preserveReady)
					{
						layer.texture.Reset();
						layer.normalMap.Reset();
						layer.materialMap.Reset();
					}
					layer.stagedTexture.Reset();
					layer.stagedNormal.Reset();
					layer.stagedMaterial.Reset();
					layer.flowMap.Reset();
					layer.stagedFlow.Reset();
					layer.flowMask.Reset();
					layer.stagedFlowMask.Reset();
					layer.loaded = false;
					layer.retry = {};
				}
				if (!preserveReady) {
					overlay.active = false;
					overlay.glowField.Reset();overlay.haloField.Reset();
				}
			}
		if (!preserveReady) {
			_textureBytes.clear();ResetSceneColor();_materialScene.Reset();
		}
		_texturesLoaded = false;
		REX::INFO("texture reload queued; preserve ready art={}", preserveReady);
	}

	void Renderer::ResetSession()
	{
		std::scoped_lock lock(_mutex);
		++_sessionGeneration;++_instanceGeneration;++_defaultRequestSerial;
		_definitionWorker.CancelAll();_pendingOwned.clear();_renderFaulted=false;
		_textureWorker.CancelAll();
		_visibilityProbe.Reset();
		_textureRequests.clear();
		_overlays.clear();
		_pendingDefault.clear();
		_hasPendingDefault = _defaultResourceReload = false;
		_pendingPath.clear();
		_activePath.clear();
		_lastError.clear();
		_textureCache.clear();
		_textureBytes.clear();ResetSceneColor();_materialScene.Reset();_sceneFailures=0;
		_gpuProfiler.ResetDevice();_gpuProfiler.SetEnabled(false);_cpuDraw={};_cpuUpload={};_cpuCopy={};_cpuLighting={};_residentMiB={};_residentPeakBytes=0;
		_sceneStudy.Reset();
		_nvLensNeutral=0.f;
		_sceneCaptureAttempts=_sceneCaptureFailures=_sceneCaptureThrottled=_sceneCopyCount=0;
		_uploadCount=_textureUseSerial=0;_lastUploadMs=_maxUploadMs=0;
		_texturesLoaded = false;
		_visible = false;
		_lightCaptureUntil = _lightCaptureNextLog = 0;
		_directionalPoc=_directionalAudit=false;_directionalPoll=_directionalLog=0;_directionalInput={};
		_engineLighting=_engineLightingAudit=false;_engineLightingPoll=_engineLightingLog=0;
		_nvProbe=false;_nvProbePoll=_nvProbeLog=0;_nvLastLogged={};EnableNightVisionProbe(false);
		_engineLightingFrames=_engineLightingActive=0;_environmentLighting={};
		ResetEngineLightingCapture();
		ResetOutdoorSunVisibility();
		_breathCameraState = nullptr;
		ResetMotion();
		_opacityFade.Set(1);
		_opacity = 1;
		REX::INFO("session reset: definitions, handles, async work and resources invalidated");
	}

	void Renderer::HideAll()
	{
		std::scoped_lock lock(_mutex);
		_visible = false;
		PruneTextureRequests();
		REX::INFO("HideAll");
	}

	void Renderer::SetEffect(int index)
	{
		std::scoped_lock lock(_mutex);
		if (index < 0) {
			return;
		}
		_effectIndex = index % kEffectCount;
		REX::INFO("effect {} ({})", _effectIndex, EffectName(_effectIndex));
	}

	bool Renderer::SetLayerOpacity(int layerIndex, float value)
	{
		std::scoped_lock lock(_mutex);
		if(!std::isfinite(value)) return false;
		int i = 0;
		for (auto& overlay : (_hasPendingDefault ? _pendingDefault : _overlays)) {
			if (overlay.handle != 0) continue;
			for (auto& layer : overlay.layers) {
				if (i == layerIndex) {
					layer.definition.opacity = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
					return true;
				}
				++i;
			}
		}
		return false;
	}

	void Renderer::SetShaderParam(int slot, float value) noexcept
	{
		std::scoped_lock lock(_mutex);
		if (slot >= 0 && slot < 4 && std::isfinite(value)) {
			_shaderParams[slot] = value;
		}
	}

	float Renderer::GetShaderParam(int slot) const noexcept
	{
		std::scoped_lock lock(_mutex);
		return (slot >= 0 && slot < 4) ? _shaderParams[slot] : 0.0f;
	}

	int Renderer::GetActiveLayerCount() const noexcept
	{
		std::scoped_lock lock(_mutex);
		int count = 0;
		for (const auto& overlay : (_hasPendingDefault ? _pendingDefault : _overlays)) {
			if (overlay.handle != 0) continue;
			count += static_cast<int>(overlay.layers.size());
		}
		return count;
	}

	std::string Renderer::GetActivePath() const
	{
		std::scoped_lock lock(_mutex);
		return _hasPendingDefault ? _pendingPath : _activePath;
	}

	std::string Renderer::GetLastError() const
	{
		std::scoped_lock lock(_mutex);
		return _lastError;
	}

	std::string Renderer::GetLoadState() const
	{
		std::scoped_lock lock(_mutex);
		int ready = 0, failed = 0, total = 0;
		for (const auto& overlay : (_hasPendingDefault ? _pendingDefault : _overlays)) {
			if (overlay.handle != 0) continue;
			for (const auto& layer : overlay.layers) {
				++total;
				if (layer.loaded) ++ready;
				else if (layer.retry.Exhausted()) ++failed;
			}
		}
		if (total == 0) return "empty";
		if (ready == total) return "ready";
		if (ready + failed < total) return "loading";
		return ready > 0 ? "partial" : "failed";
	}

	std::string Renderer::DescribeActive() const
	{
		std::scoped_lock lock(_mutex);
		std::string out;
		for (const auto& overlay : _overlays) {
			if (!out.empty()) {
				out += "; ";
			}
			std::size_t ready = 0;
			for (const auto& layer : overlay.layers) {
				if (layer.loaded) {
					++ready;
				}
			}
			out += overlay.definition.name + "[" + std::to_string(ready) + "/" +
				std::to_string(overlay.layers.size()) + " textures ready; breath=" +
				(overlay.breath.enabled ? "on" : "off") + " film=" + std::to_string(overlay.breath.film) +
				" autoLight=" + (overlay.environmentLighting.enabled ? "on" : "off") +
				" envGain=" + std::to_string(overlay.environmentLighting.gain) +
				" rain="+std::to_string(overlay.rain.rate)+" wet="+std::to_string(overlay.rain.wetness)+"]";
		}
		const auto cpu=_textureWorker.GetStats();std::size_t cacheBytes=0;
		for(const auto& [key,c]:_textureCache)cacheBytes+=c.bytes;
		out+=(out.empty()?"(none)":"")+std::string(" resources{cpuJobs=")+std::to_string(cpu.jobs)+
			" cpuMiB="+std::to_string(cpu.bytes/1048576.0)+" cacheMiB="+std::to_string(cacheBytes/1048576.0)+
			" uploads="+std::to_string(_uploadCount)+" lastMs="+std::to_string(_lastUploadMs)+" maxMs="+std::to_string(_maxUploadMs)+"}";
		const auto weather=ReadWeatherSample();
		out+=" weather{valid="+std::to_string(weather.valid)+" outdoors="+std::to_string(weather.outdoors)+" rain="+std::to_string(weather.rain)+"}";
		out+=" scene{MiB="+std::to_string(_sceneBytes/1048576.0)+" copies="+std::to_string(_sceneCopyCount)+" error="+_sceneFailureReason+"}";
		return out;
	}

	bool Renderer::HasInnerWork()
	{
		std::scoped_lock lock(_mutex);
		return _sceneStudy.RecordingInnerOrder() || _lateStockTarget;
	}

	namespace {
		bool LateOutputMatches(ID3D11RenderTargetView* target,ID3D11Device* device,unsigned width,unsigned height)
		{
			if(!target||!device||width<128||height<72)return false;
			D3D11_RENDER_TARGET_VIEW_DESC view{};target->GetDesc(&view);
			if(view.Format!=DXGI_FORMAT_R8G8B8A8_UNORM || view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || view.Texture2D.MipSlice!=0)return false;
			Microsoft::WRL::ComPtr<ID3D11Device> actual;target->GetDevice(&actual);
			if(actual.Get()!=device)return false;
			Microsoft::WRL::ComPtr<ID3D11Resource> resource;target->GetResource(&resource);
			Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
			if(!resource||FAILED(resource.As(&texture)))return false;
			D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
			return desc.ArraySize==1 && desc.MipLevels==1 && desc.SampleDesc.Count==1 && width<=desc.Width && height<=desc.Height;
		}
	}

	void Renderer::DrawLateStockNV()
	{
		std::scoped_lock lock(_mutex);
		if(!_lateStockTarget)return;
		auto target=std::move(_lateStockTarget);
		if(target.Get()!=static_cast<ID3D11RenderTargetView*>(GetEngineBackBufferRTV()) ||
			!LateOutputMatches(target.Get(),_device.Get(),_lateStockWidth,_lateStockHeight)) {
			_lateStockRejected=true;
			REX::WARN("stock NV late visor: output view changed; restoring original route next frame");
			return;
		}
		try {DrawLayers(target.Get(),_lateStockWidth,_lateStockHeight,true);}
		catch(...) {
			_lateStockRejected=true;
			REX::WARN("stock NV late visor: draw failed; restoring original route next frame");
			return;
		}
		if(!_lateStockLogged) {
			_lateStockLogged=true;
			REX::INFO("stock NV late visor: output RGBA8 active={}x{}",_lateStockWidth,_lateStockHeight);
		}
	}

	void Renderer::FinishLateStockNV()
	{
		std::scoped_lock lock(_mutex);
		if(!_lateStockTarget)return;
		_lateStockTarget.Reset();_lateStockRejected=true;
		REX::WARN("stock NV late visor: expected checkpoint missed; restoring original route next frame");
	}

	void Renderer::ObserveInnerOrder(unsigned branch)
	{
		std::scoped_lock lock(_mutex);
		if(!_sceneStudy.RecordingInnerOrder())return;
		auto* scene=static_cast<ID3D11RenderTargetView*>(GetEngineSceneColorRTV());
		auto* output=static_cast<ID3D11RenderTargetView*>(GetEngineBackBufferRTV());
		_sceneStudy.OrderStage(_context.Get(),scene,1,0,0,branch);
		if(_sceneStudy.WantsInnerMarker())_sceneStudy.PaintInnerMarker(_context.Get(),output,branch);
		_sceneStudy.OrderStage(_context.Get(),output,2,0,0,branch);
	}

	void Renderer::ObserveVisibilityStage(const char* stage)
	{
		std::scoped_lock lock(_mutex);
		if(_sceneStudy.RecordingOrder() && !_sceneStudy.RecordingInnerOrder() && std::string_view(stage)=="ui-exit") {
			_sceneStudy.OrderStage(_context.Get(),static_cast<ID3D11RenderTargetView*>(GetEngineSceneColorRTV()),1);
			_sceneStudy.OrderStage(_context.Get(),static_cast<ID3D11RenderTargetView*>(GetEngineBackBufferRTV()),2);
		}
		try {_visibilityProbe.Stage(stage,_context.Get());}
		catch(...) {_visibilityProbe.Reset();REX::WARN("visibility probe checkpoint failed; disabled");}
	}

	void Renderer::DrawIntoCurrentTarget(bool allowLateStockNV)
	{
		std::scoped_lock lock(_mutex);
		RevokeNVReplacementDrawn();
		// Camera-specific artwork is gated at this draw boundary, before any
		// Papyrus event/fade can catch up. Do not modify requested visibility.
		const int camera=GetEngineCameraState();
		const unsigned openMenus=OpenMenuMask();
		for(auto& overlay:_overlays) {
			overlay.cameraVisibility.Observe(InstanceAllows(overlay,openMenus), Unrestricted(overlay));
		}
		static int loggedCamera=-2;static double nextCameraLog{};
		const double now=MonotonicSeconds();
		if(camera!=loggedCamera && now>=nextCameraLog) {
			REX::INFO("native camera visibility: state={} firstPerson={} thirdPerson={} (per-definition gate, no Papyrus delay)",camera,camera==0,camera==8);
			loggedCamera=camera;nextCameraLog=now+.5;
		}
		_visibilityProbe.Begin(HasDrawableLayers(),_context.Get());
		if(_visibilityProbe.Sampling()) {
			REX::INFO("[visibility-probe] global visible={} opacity={:.4f} faulted={} owners={}",_visible,_opacity,_renderFaulted,_overlays.size());
			for(const auto& o:_overlays)
				REX::INFO("[visibility-probe] instance handle={} visible={} active={} opacity={:.4f} layers={} envGain={:.4f}",o.handle,o.visible,o.active,o.opacity.value,o.layers.size(),o.environmentLighting.gain);
		}
		const auto submit=[&] {
		if(_renderFaulted){_visibilityProbe.outcome="render-faulted";return;} // no updates after fatal draw
		// Advance even at zero opacity so a fade-in can resume drawing.
		TickTime();
		if (!HasDrawableLayers()) {
			_visibilityProbe.outcome="no-drawable-layers";return;
		}

		// Observe swapchain replacement before drawing, not one Present later.
		auto* engineChain=static_cast<IDXGISwapChain*>(GetEngineSwapChain());
		if(engineChain && engineChain!=_swapChain.Get()) {
			ResetOutdoorSunVisibility();
			_swapChain=engineChain;_device.Reset();_context.Reset();ResetMotion();
		}
		if(!EnsureDevice()){_visibilityProbe.outcome="device-unavailable";return;}

		// Render_UI explicitly consumes logical scene input 1. OM RTV0 can
		// instead be the refraction-data surface left by the last geometry draw.
		// Resolve afresh each frame and retain only for this submission; never
		// cache a physical index/pointer or fall back to the incoming data RTV.
		const bool sceneInput=CurrentDrawPoint()==DrawPoint::AfterUI;
		Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
		if(sceneInput)target=static_cast<ID3D11RenderTargetView*>(GetEngineSceneColorRTV());
		else _context->OMGetRenderTargets(1,target.GetAddressOf(),nullptr);
		if(!target) {
			if(_rtvFailures++<3)REX::WARN("pre-HUD {} target unavailable; skipping without bound-target fallback",sceneInput?"logical scene input 1":"bound");
			_visibilityProbe.outcome=sceneInput?"scene-target-unavailable":"no-bound-rtv";return;
		}
		Microsoft::WRL::ComPtr<ID3D11Device> targetDevice;
		target->GetDevice(&targetDevice);
		if(targetDevice.Get()!=_device.Get()) {
			_visibilityProbe.outcome="target-device-mismatch";return;
		}
		Microsoft::WRL::ComPtr<ID3D11Resource> resource;target->GetResource(&resource);
		Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
		if(!resource || FAILED(resource.As(&texture))) {
			_visibilityProbe.outcome="invalid-scene-resource";return;
		}
		D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
		D3D11_RENDER_TARGET_VIEW_DESC view{};target->GetDesc(&view);
		if(!desc.Width || !desc.Height || desc.ArraySize!=1 || desc.MipLevels!=1 ||
			(view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D && view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2DMS) ||
			(view.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D && view.Texture2D.MipSlice!=0)) {
			_visibilityProbe.outcome="invalid-scene-subresource";return;
		}
		switch(view.Format) {
		case DXGI_FORMAT_R11G11B10_FLOAT:case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R10G10B10A2_UNORM:
		case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
		case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:break;
		default:_visibilityProbe.outcome="invalid-scene-format";return;
		}
		D3D11_VIEWPORT incoming{};
		UINT viewportCount=1;
		_context->RSGetViewports(&viewportCount,&incoming);
		const auto extent=SelectRenderExtent(desc.Width,desc.Height,viewportCount,
			incoming.TopLeftX,incoming.TopLeftY,incoming.Width,incoming.Height);
		const unsigned width=extent.width,height=extent.height;
		if(_rtvDescLogged++==0 || width!=_activeWidth || height!=_activeHeight) {
			REX::INFO("pre-HUD draw: active={}x{} allocation={}x{} incomingViewport={}x{}@({},{}) count={} {} RTV {:p} format {}",
				width,height,desc.Width,desc.Height,incoming.Width,incoming.Height,incoming.TopLeftX,incoming.TopLeftY,
				viewportCount,sceneInput?"logical scene input 1":"bound fallback",static_cast<void*>(target.Get()),unsigned(view.Format));
			_activeWidth=width;_activeHeight=height;
		}

		// Defer a ready stock-NV visor. Generic overlays that do not request
		// neutral lens transmission in their definition keep their draw point.
		if(allowLateStockNV && !_lateStockRejected && sceneInput &&
			viewportCount==1 && incoming.TopLeftX==0 && incoming.TopLeftY==0 &&
			incoming.Width==float(width) && incoming.Height==float(height)) {
			bool opted=false,other=false;
			for(const auto& o:_overlays) {
				if(!CameraAllows(o)||!o.active||!(o.handle==0?_visible:o.visible)||
					(o.handle==0?_opacity:o.opacity.value)<=0)continue;
				if(std::any_of(o.layers.begin(),o.layers.end(),[&](const auto& l){return Drawable(l)&&l.definition.glass.enabled&&l.definition.glass.neutralTintDuringNightVision;}))opted=true;
				else other=true;
			}
			auto* output=static_cast<ID3D11RenderTargetView*>(GetEngineBackBufferRTV());
			NVReplacementState observed{};
			if(opted && !other && ReadNVReplacementState(MonotonicSeconds(),observed) && observed.strength>0.f &&
				LateOutputMatches(output,_device.Get(),width,height)) {
				_lateStockTarget=output;_lateStockWidth=width;_lateStockHeight=height;
				_visibilityProbe.outcome="deferred-to-stock-nv-output";return;
			}
		}

		// Both layer scene-copy/refraction and the independent diagnostic marker
		// use this same selected colour view. Their guards restore the ORIGINAL
		// incoming data target/state, without ever writing that target's pixels.
		DrawLayers(target.Get(),width,height);
		_visibilityProbe.Marker(_context.Get(),target.Get(),width,height);
		};
		submit();
		_visibilityProbe.Finish(_context.Get());
	}

	void Renderer::DrawFrame(IDXGISwapChain* swapChain)
	{
		std::scoped_lock lock(_mutex);
		if(CurrentDrawPoint()==DrawPoint::Present) RevokeNVReplacementDrawn();
		// Shared Present implementations may also serve foreign/plugin swapchains.
		if(!swapChain || swapChain!=static_cast<IDXGISwapChain*>(GetEngineSwapChain())) return;
		if(_sceneStudy.RecordingOrder())
			_sceneStudy.OrderStage(_context.Get(),static_cast<ID3D11RenderTargetView*>(GetEngineBackBufferRTV()),3);
		_visibilityProbe.Present(HasDrawableLayers(),_context.Get(),_visibilityProbe.Active() ?
			static_cast<ID3D11RenderTargetView*>(GetEngineBackBufferRTV()) : nullptr);
		if(_renderFaulted)return;
		if (CurrentDrawPoint() == DrawPoint::Present) TickTime();
		if (_drawCount < 3) {
			REX::INFO("DrawFrame #{} visible={} opacity={:.2f} overlays={}",
				_drawCount, _visible, _opacity, _overlays.size());
			++_drawCount;
		}

		if (!swapChain || !HasDrawableLayers()) {
			return;
		}
		// Pending-only default definitions must also progress on the Present fallback.

		// Once a mid-frame anchor is drawing, Present must not draw again: that
		// would put a second copy on top of the HUD, defeating the purpose.
		if (CurrentDrawPoint() != DrawPoint::Present) {
			if (_swapChain.Get() != swapChain) {
				ResetOutdoorSunVisibility();
				_swapChain = swapChain;
				_device.Reset();_context.Reset();ResetMotion();
			}
			return;
		}

		if (_swapChain.Get() != swapChain) {
			ResetOutdoorSunVisibility();
			_swapChain = swapChain;
			_device.Reset();
			_context.Reset();
		}

		if (!EnsureDevice()) {
			return;
		}

		auto* engineRTV = static_cast<ID3D11RenderTargetView*>(GetEngineBackBufferRTV());
		if (!engineRTV) {
			if (_rtvFailures++ < 3) {
				REX::ERROR("engine backbuffer RTV is null; cannot draw");
			}
			return;
		}

		unsigned width = 0;
		unsigned height = 0;
		if (!GetEngineBackBufferSize(width, height)) {
			if (_rtvFailures++ < 3) {
				REX::ERROR("engine backbuffer size unavailable; cannot draw");
			}
			return;
		}

		if (_rtvDescLogged++ == 0) {
			REX::INFO("backbuffer {}x{} via the engine RTV ({:p})", width, height,
				static_cast<void*>(engineRTV));
		}

		DrawLayers(engineRTV, width, height);
	}
}

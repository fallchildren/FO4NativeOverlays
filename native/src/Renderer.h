// Native pre-UI renderer with Present fallback. All immediate-context work stays
// on rendering; a bounded CPU worker prepares DDS bytes without engine access.
// Every touched graphics state is restored.

#pragma once

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <chrono>
#include <mutex>

#include "REX/LOG.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "Overlay.h"
#include "ViewMotion.h"
#include "Transition.h"
#include "LoadRetry.h"
#include "PipelineRetry.h"
#include "Locomotion.h"
#include "Breath.h"
#include "Rain.h"
#include "TextureWorker.h"
#include "DefinitionWorker.h"
#include "ShaderWorker.h"
#include "GpuProfiler.h"
#include "DiagnosticCapture.h"
#include "SceneStudy.h"
#include "VisibilityProbe.h"
#include "DirectionalLighting.h"
#include "EngineLighting.h"
#include "MaterialDiagnostics.h"
#include "MaterialScene.h"
#include "NightVisionGlowField.h"
#include "NightVision.h"
#include "CameraVisibility.h"
#include "BloodAppearance.h"
#include "NightVisionEvaluation.h"
#include <unordered_set>
#include <unordered_map>

namespace ovl
{
	// One drawable layer: the definition plus its GPU resources.
	struct RenderLayer
	{
		Layer definition;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> normalMap;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> materialMap;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> flowMap, flowMask;
		// Preparation readiness, not proof of presentation. Staged views can be
		// complete while another layer still prevents the overlay-wide commit.
		bool loaded{ false };
		// Complete replacement set is committed atomically; old views survive reload.
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> stagedTexture, stagedNormal, stagedMaterial, stagedFlow, stagedFlowMask;
		LoadRetry retry;
		float timelineTime{ 0.0f };
	};

	// A resolved overlay: definition with its layers and a base directory for
	// relative texture paths.
	struct RenderOverlay
	{
		OverlayDefinition definition;
		// Handle zero is the legacy/global API slot; positive handles are owned.
		std::int32_t handle{ 0 };
		std::string owner;
		int drawOrder{};
		std::uint64_t definitionTicket{};
		std::string requestedPath, reloadState{"idle"}, lastError;
		bool lightOverride[2]{}, ambientOverride{}, autoLightOverride{};
		bool visible{ true };
		OpacityTransition opacity;
		CameraVisibilityTransition cameraVisibility;
		BloodAppearance bloodAppearance;
		float params[4]{ 1, 1, 1, 0 };
		// Declarative gating state. Intents are volatile: cleared on load and on
		// release, and they can only veto or scale what the definition allows.
		bool wornSatisfied{ true };
		bool intentHidden{};
		std::unordered_map<std::string, float> intents;
		std::vector<RenderLayer> layers;
		bool active{ false }; // has a committed complete set; kept true during reload
		ViewMotion motion;
		Locomotion locomotion;
		Breath breath;
		Rain rain;
		InteriorLightingState interiorLighting;
		NightVisionGlowField glowField;
		NightVisionHaloField haloField;
		const char* haloAuditOutcome{"not-requested"};
		std::uint64_t haloAuditRevision{};
		double haloAuditNext{};
		ShaderQuadConstants glowSourceQuad{};
		EnvironmentLightState environmentLighting;
		std::map<std::string, ViewMotion> groupMotion;
	};

	class Renderer
	{
	public:
		static Renderer* GetSingleton();

		// Installs the Present hook. Safe to call repeatedly; only the first
		// call does work. Returns false if the swapchain is not available yet,
		// in which case call it again later.
		bool Install();

		bool IsInstalled() const noexcept { return _installed; }

		// Stages the default set; prior ready art survives until atomic commit.
		// CPU preparation is async; D3D creation occurs only inside rendering.
		void SetOverlays(std::vector<OverlayDefinition> definitions);

		// Global opacity multiplier, 0..1. This is the MCM slider's value.
		void SetOpacity(float value) noexcept { std::scoped_lock lock(_mutex); _opacityFade.Set(value); _opacity = _opacityFade.value; }
		void FadeOpacity(float target, float seconds) { std::scoped_lock lock(_mutex); _opacityFade.FadeTo(target, seconds); _opacity = _opacityFade.value; }
		float GetOpacity() const noexcept { std::scoped_lock lock(_mutex); return _opacity; }

		// Shown/hidden. Hiding is a state change, not a reload; that is what
		// avoids the flicker the old framework had.
		// Log transitions without flooding the log on repeated polling calls.
		void SetVisible(bool value) noexcept
		{
			std::scoped_lock lock(_mutex);
			if (value != _visible) {
				REX::INFO("SetVisible({}) from Papyrus", value);
			}
			_visible = value;
		}
		bool IsVisible() const noexcept { std::scoped_lock lock(_mutex); return _visible; }
		// Logical drawing state; texture readiness is reported separately in the log.
		bool IsShown() const noexcept;
		std::int32_t CreateInstance(const std::string& owner, const std::string& path);
		bool ReleaseInstance(const std::string& owner, std::int32_t handle);
		bool ReloadInstance(const std::string& owner, std::int32_t handle, const std::string& path);
		std::string GetInstancePath(const std::string& owner, std::int32_t handle) const;
		std::string GetInstanceRequestedPath(const std::string& owner, std::int32_t handle) const;
		std::string GetInstanceReloadState(const std::string& owner, std::int32_t handle) const;
		std::string GetInstanceLastError(const std::string& owner, std::int32_t handle) const;
		std::string DescribeInstance(const std::string& owner, std::int32_t handle) const;
		bool SetInstanceOrder(const std::string& owner, std::int32_t handle, int order);
		int GetInstanceOrder(const std::string& owner, std::int32_t handle) const;
		void DisableRendering();
		void SetProfilingEnabled(bool enabled);
		std::string GetProfilingStats() const;
		void ResetInstances();
		void ResetSession();
		bool SetInstanceVisible(const std::string& owner, std::int32_t handle, bool value);
		// Declarative intent surface (3.0). Validation lives here so a typo can
		// never silently do nothing; unknown keys are refused, not ignored.
		bool SetInstanceIntent(const std::string& owner, std::int32_t handle, const std::string& key, bool value);
		bool SetInstanceNumber(const std::string& owner, std::int32_t handle, const std::string& key, float value);
		bool ClearInstanceIntent(const std::string& owner, std::int32_t handle, const std::string& key);
		bool FadeInstanceOpacity(const std::string& owner, std::int32_t handle, float target, float seconds);
		bool SetInstanceParam(const std::string& owner, std::int32_t handle, int slot, float value);
		bool SetInstanceBreathEnabled(const std::string& owner, std::int32_t handle, bool enabled);
		bool SetInstanceRainEnabled(const std::string& owner, std::int32_t handle, bool enabled);
		bool SetInstanceRainExposure(const std::string& owner, std::int32_t handle, float exposure);
		bool SetInstanceLightColor(const std::string& owner, std::int32_t handle, int slot, float red, float green, float blue);
		bool SetInstanceInteriorAmbient(const std::string& owner, std::int32_t handle, float red, float green, float blue);
		bool SetInstanceAutoLighting(const std::string& owner, std::int32_t handle, bool enabled);
		bool CaptureEnvironmentLight(float seconds);
		std::string GetInstanceState(const std::string& owner, std::int32_t handle) const;
		bool RestartInstanceTimeline(const std::string& owner, std::int32_t handle, int layer);

		// --- scripted control -------------------------------------------------
		// These exist so Papyrus drives everything and the plugin needs no item
		// binding of its own: a script knows what is worn, what the player is
		// doing and when to change anything, and none of that has to be
		// re-derived natively.

		// Shows the overlay with the layers of a named definition, loading its
		// textures on demand. Replaces the whole active set.
		bool ShowOverlay(const std::string& path);

		// Convenience: load a definition file, then show it.
		bool ShowFile(const std::string& path);

		void HideAll();
		void ReloadTextures(bool preserveReady = true);

		// Effect index from Effects.h; -1 leaves it alone.
		bool SetAmbientLight(float red, float green, float blue);
		void SetMotionIntensity(float value);
		float GetMotionIntensity() const;
		void ResetMotion();
		void SetEffect(int index);
		int GetEffect() const noexcept { std::scoped_lock lock(_mutex); return _effectIndex; }
		void SetAutoCycle(bool value) noexcept { std::scoped_lock lock(_mutex); _autoCycle = value; }
		bool GetAutoCycle() const noexcept { std::scoped_lock lock(_mutex); return _autoCycle; }

		// Per-layer opacity, for fading individual layers from a script.
		bool SetLayerOpacity(int layerIndex, float value);

		// Free parameter slot forwarded to the shader (timing.w is the effect
		// index, so scripts get params.x..w via SetShaderParam).
		void SetShaderParam(int slot, float value) noexcept;
		float GetShaderParam(int slot) const noexcept;

		// Report state back to Papyrus.
		int GetActiveLayerCount() const noexcept;
		std::string GetActivePath() const;
		std::string GetLoadState() const;
		std::string GetLastError() const;
		std::string DescribeActive() const;

		// Called from the before-UI hook. Draws into whatever render target the
		// engine currently has bound, which is the frame we are mid-way through
		// building, so the UI pass lands on top of us.
		void DrawIntoCurrentTarget(bool allowLateStockNV=false);
		void DrawLateStockNV();
		void FinishLateStockNV();
		// CPU-only checkpoint; no drawing outside the accepted anchor.
		void ObserveVisibilityStage(const char* stage);
		bool HasInnerWork();
		void ObserveInnerOrder(unsigned branch);

		// The immediate context, for frame-order probing.
		ID3D11DeviceContext* Context() const noexcept { return _context.Get(); }

		// Called from the Present hook. Public because the hook is a free
		// function; not intended for other callers.
		void DrawFrame(IDXGISwapChain* swapChain);

	private:
		void SetProfilingEnabledLocked(bool enabled);
		std::string ProfilingStatsLocked() const;
		void TickDiagnosticProfiling();
		DiagnosticCapture _diagnosticCapture;
		SceneStudy _sceneStudy;
		std::uint64_t _materialCopyCount{},_materialCopyFailures{};
		Renderer() = default;
#ifdef NATIVE_OVERLAYS_TESTS
		friend struct RendererTestAccess;
		bool _testStructuredFault{};
#endif
		const RenderOverlay* FindInstance(const std::string& owner, std::int32_t handle) const;
		static RenderOverlay StageOverlay(OverlayDefinition definition);
		void PollDefinitionReloads();
		void CommitInstanceReloads();
		void SortOverlays();
		DefinitionWorker _definitionWorker;
		std::uint64_t _sessionGeneration{1}, _instanceGeneration{1}, _defaultRequestSerial{};
		bool _renderFaulted{};
		VisibilityProbe _visibilityProbe;
		GpuProfiler _gpuProfiler;
		MetricWindow _cpuDraw, _cpuUpload, _cpuCopy, _cpuLighting, _residentMiB;
		std::size_t _residentPeakBytes{};
		std::uint64_t _sceneCaptureAttempts{}, _sceneCaptureFailures{}, _sceneCaptureThrottled{};

		bool EnsureDevice();
		bool HasDrawableLayers() const;
		RenderOverlay* FindInstance(const std::string& owner, std::int32_t handle);
		std::int32_t _nextInstance{ 1 };
		bool EnsurePipelineObjects();
		void PrepareShaderBytecode(const PipelineInputs& inputs);
		// Device-independent bytecode survives device/session resets. Source edits
		// supersede its ticket; only GPU object creation runs on rendering.
		ShaderWorker _shaderWorker{CompileOverlayShaders};
		PipelineInputs _shaderInputs{};
		std::uint64_t _shaderTicket{};

		void TickTime();
		void TickBreath();
		void TickRain();
		bool CaptureSceneColor(ID3D11RenderTargetView* target, unsigned width, unsigned height);
		unsigned _activeWidth{}, _activeHeight{};
		void ResetSceneColor();
		void TickEnvironmentLighting();
		double _lightCaptureUntil{}, _lightCaptureNextLog{}, _environmentDiagnosticNextLog{};
		// Developer-only local PoC. File opt-in; disabled by default.
		bool _directionalPoc{}, _directionalAudit{};
		double _directionalPoll{}, _directionalLog{};
		DirectionalLightInput _directionalInput;
		// Engine lighting candidate: separate opt-in file, no Quad ABI change.
		bool _engineLighting{}, _engineLightingAudit{};
		double _engineLightingPoll{}, _engineLightingLog{};
		float _engineAmbientGain{ 1.f };
		std::uint32_t _engineLightingFrames{}, _engineLightingActive{};
		EnvironmentLightingSample _environmentLighting;
		MaterialDiagnosticWatcher _materialDiagnostics;
		std::uint64_t _materialDiagnosticRevision{};
		MaterialScene _materialScene;
		// Observe-only NV probe (developer opt-in file). No NV API and no shader.
		bool _nvProbe{};
		double _nvProbePoll{}, _nvProbeLog{}, _nvProbeChangeLog{};
		bool _nvReplace{}; NVReplacementState _nvState{}; ShaderNightVisionConstants _nvConstants{};
		float _nvLensNeutral{};
		Microsoft::WRL::ComPtr<ID3D11RenderTargetView> _lateStockTarget;
		unsigned _lateStockWidth{},_lateStockHeight{};
		bool _lateStockRejected{},_lateStockLogged{},_lateStockGlowLogged{};
		bool _nvSubmitted{}, _sceneLinear{}; double _nvPassLog{}; int _nvPassLogged{}; int _nvBindLogged{}; int _nvToneLogged{-1}; double _sceneProbeNext{};
		NightVisionProbeSample _nvLastLogged;
		void TickMotion();
		float _motionIntensity{ 1.0f };
		float _ambientTarget[3]{ 1, 1, 1 };
		SpringValue _ambient[3]{ {1, 0}, {1, 0}, {1, 0} };
		const void* _lastCameraState{ nullptr };
		void TickEffects(float dt);
		static const char* EffectName(int index);
		bool ReloadShaderIfChanged();
		bool LoadTextures();
		std::size_t ResidentTextureBytes();
		void TrimTextureCache(std::size_t incoming = 0);
		void PruneTextureRequests();
		static bool Drawable(const RenderLayer& layer);
		// Engine-driven blood: 0 hides the layer, otherwise scales it by the level
		// the game reports, capped by the authored ceiling.
		static float BloodFactor(const RenderLayer& layer);
		struct CachedTexture
		{
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
			std::filesystem::file_time_type stamp{};
			std::uint64_t lastUse{ 0 };
			std::size_t bytes{};
			bool directionalAtlas{};
			bool heightAtlas{};
		};
		bool _directionalVisibilityShaderAvailable{};
		bool _heightShadowShaderAvailable{};
		std::unordered_map<std::string, CachedTexture> _textureCache;
		std::unordered_map<ID3D11ShaderResourceView*, std::size_t> _textureBytes;
		struct TextureRequest { std::uint64_t ticket{}; };
		std::unordered_map<std::string, TextureRequest> _textureRequests;
		TextureWorker _textureWorker;
		std::uint64_t _textureUseSerial{ 0 }, _uploadCount{};
		double _lastUploadMs{}, _maxUploadMs{};
		static constexpr std::size_t kCacheBytes=128*1024*1024;
		std::size_t ResidentBudgetBytes() const noexcept;

		// Draws all ready layers into `target`, saving and restoring every
		// pipeline state it touches.
		void DrawLayers(ID3D11RenderTargetView* target, unsigned width, unsigned height, bool lateStockNV=false);

		// The draw itself, assuming state is already saved.
		void DrawBoundLayers(ID3D11RenderTargetView* target, unsigned width, unsigned height, bool lateStockNV);
		bool DrawNightVisionPass(ID3D11RenderTargetView* target,bool referenceTone);
		void PrepareNightVisionGlow(unsigned width,unsigned height,
			const MaterialProjection* projection,const MaterialDiagnosticControl& diagnostic,std::uint64_t diagnosticRevision,bool stockGlow);
		void DrawNightVisionHalation(RenderOverlay& overlay,ID3D11RenderTargetView* target,
			unsigned width,unsigned height,const MaterialDiagnosticControl& diagnostic,std::uint64_t revision);
		void ProbeSceneCopy();
		void LogProbeTexels(ID3D11Texture2D* texture, const char* what);

		bool _installed{ false };
		int _drawCount{ 0 };
		int _loggedDraws{ 0 }, _loggedMaterialDraws{ 0 };
		int _rtvFailures{ 0 };
		int _rtvDescLogged{ 0 };
		unsigned _lastWidth{}, _lastHeight{};
		bool _visible{ true };
		bool _pipelineReady{ false };
		PipelineRetry _pipelineRetry;
		bool _glassShaderAvailable{ false }, _glassStageWarning{ false };
		bool _sceneVisibilityShaderAvailable{ false };
		bool _sceneShadowAttenuationAvailable{ false };
		bool _texturesLoaded{ false };
		float _opacity{ 1.0f };
		OpacityTransition _opacityFade;

		Microsoft::WRL::ComPtr<IDXGISwapChain> _swapChain;
		Microsoft::WRL::ComPtr<ID3D11Device> _device;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> _context;

		// True when the bound target is linear (R11G11B10_FLOAT etc), so shader
		// output needs sRGB->linear decoding. Set from the bound RTV's format.
		bool _targetIsSrgb{ false };
		bool _targetIsLinear{ false };

		// Effect cycling. Effects are stepped by a timer for automatic review and
		// by touching a file for manual control, neither of which needs an input
		// hook (there is no key binding system yet).
		int _effectIndex{ 0 };
		float _effectTimer{ 0.0f };
		bool _autoCycle{ false };
		const void* _breathCameraState{ nullptr };
		std::filesystem::file_time_type _triggerStamp{};

		// Time base for shader animation and hot reload.
		float _elapsedSeconds{ 0.0f };
		float _lastDelta{ 0.016f };
		std::uint64_t _frameCount{ 0 };
		std::filesystem::file_time_type _shaderStamp{};

		Microsoft::WRL::ComPtr<ID3D11VertexShader> _vs;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> _ps, _artworkPS;
		std::uint64_t _profileLayoutEpoch{};
		Microsoft::WRL::ComPtr<ID3D11PixelShader> _glowPS, _glowMaskPS, _haloPS;
		Microsoft::WRL::ComPtr<ID3D11BlendState> _glowMaskBlend, _haloBlend;
		Microsoft::WRL::ComPtr<ID3D11Buffer> _glowCB;
		Microsoft::WRL::ComPtr<ID3D11InputLayout> _layout;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> _sampler;
		Microsoft::WRL::ComPtr<ID3D11BlendState> _blendNormal;
		Microsoft::WRL::ComPtr<ID3D11BlendState> _blendAdditive;
		Microsoft::WRL::ComPtr<ID3D11BlendState> _blendFilter;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> _sceneTexture;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> _sceneView;
		unsigned _sceneWidth{}, _sceneHeight{}, _sceneCopiesThisPass{};
		DXGI_FORMAT _sceneFormat{DXGI_FORMAT_UNKNOWN}, _sceneViewFormat{DXGI_FORMAT_UNKNOWN};
		std::size_t _sceneBytes{};
		bool _sceneValid{};
		double _sceneFailureUntil{};
		unsigned _sceneFailures{};
		std::string _sceneFailureReason;
		std::uint64_t _sceneCopyCount{};
		Microsoft::WRL::ComPtr<ID3D11Buffer> _quadCB;
		Microsoft::WRL::ComPtr<ID3D11Buffer> _envCB;
		Microsoft::WRL::ComPtr<ID3D11Buffer> _nvCB;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> _whiteSRV;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> _reflectionEnvironment;
		std::size_t _reflectionEnvironmentBytes{};

		Microsoft::WRL::ComPtr<ID3D11RasterizerState> _rasterizer;
		Microsoft::WRL::ComPtr<ID3D11DepthStencilState> _depthDisabled;

		// Papyrus calls arrive on the game thread while the overlay draws on the
		// render thread, so every access to the overlay set and the scalars it
		// reads is serialised. Without this, Show() clearing the set mid-draw
		// freed ID3D11ShaderResourceViews the draw loop was still using.
		// recursive: DrawLayers -> LoadTextures and ShowFile -> SetOverlays both
		// re-enter through a locked path.
		mutable std::recursive_mutex _mutex;
		std::vector<RenderOverlay> _overlays;
		std::vector<RenderOverlay> _pendingDefault;
		std::vector<RenderOverlay> _pendingOwned;
		bool _hasPendingDefault{}, _defaultResourceReload{};
		std::string _pendingPath;
		std::string _activePath;
		std::string _lastError;
		float _shaderParams[4]{ 1.0f, 1.0f, 1.0f, 0.0f };
	};
}

#include "Renderer.h"
#include "Settings.h"
#include "EngineSwapChain.h"
#include "REX/LOG.h"
#include <chrono>
#include <sstream>
#include <iomanip>

namespace ovl
{
void Renderer::SetProfilingEnabled(bool enabled)
{
	std::scoped_lock lock(_mutex);
	_diagnosticCapture.owned=false; // explicit API call takes ownership/cancels diagnostic timeout
	SetProfilingEnabledLocked(enabled);
}
void Renderer::SetProfilingEnabledLocked(bool enabled)
{
	_gpuProfiler.SetEnabled(enabled);
	if (enabled)
	{
		_cpuDraw = {};
		_cpuUpload = {};
		_cpuCopy = {};
		_cpuLighting = {};
		_residentMiB = {};
		_residentPeakBytes = ResidentTextureBytes();
		_sceneCaptureAttempts = _sceneCaptureFailures = _sceneCaptureThrottled = _sceneCopyCount = 0;
		_materialCopyCount=_materialCopyFailures=0;
	}
}
std::string Renderer::GetProfilingStats() const
{
	std::scoped_lock lock(_mutex);
	return ProfilingStatsLocked();
}
std::string Renderer::ProfilingStatsLocked() const
{
	std::ostringstream out;
	out << std::fixed << std::setprecision(3);
	out << "profiling{enabled=" << _gpuProfiler.Enabled() << " gpuAvailable=" << _gpuProfiler.Available()
		<< " epoch=" << _gpuProfiler.epoch << " faulted=" << _renderFaulted << " dropped=" << _gpuProfiler.dropped
		<< " invalid=" << _gpuProfiler.invalid << " queryFailures=" << _gpuProfiler.failures
		<< " queryHR=" << static_cast<unsigned long>(_gpuProfiler.lastError) << "}";
	auto metric = [&](const char *name, const MetricWindow &w)
	{
		const auto s = w.Get();
		out << ' ' << name << "{total=" << s.total << " recent=" << s.recent << " last=" << s.last << " mean=" << s.mean
			<< " p95=" << s.p95 << " max=" << s.max << '}';
	};
	metric("cpuSubmitMs", _cpuDraw);
	metric("cpuUploadMs", _cpuUpload);
	metric("cpuCaptureMs", _cpuCopy);
	metric("cpuEngineLightingMs", _cpuLighting);
	metric("gpuNoCopyMs", _gpuProfiler.dry);
	metric("gpuWithCopyMs", _gpuProfiler.wet);
	metric("gpuCopiesMs", _gpuProfiler.copy);
	metric("gpuDrawSubtotalMs",_gpuProfiler.drawTotal);
	const char* names[]={"gpuMaterialDrawMs","gpuGlassDrawMs","gpuArtworkDrawMs","gpuAuxDrawMs","gpuHaloDrawMs","gpuArtwork0DrawMs","gpuArtwork1DrawMs","gpuArtwork2DrawMs",
		"gpuMaterial0DrawMs","gpuMaterial1DrawMs","gpuMaterial2DrawMs","gpuMaterial3DrawMs","gpuMaterial4DrawMs","gpuMaterial5DrawMs"};
	for(unsigned i=0;i<std::size(names);++i)metric(names[i],_gpuProfiler.drawKinds[i]);
	out<<" detailDroppedFrames="<<_gpuProfiler.detailDrops;
	const auto capture=ReadEngineLightingFrame();
	out<<" lightingReads{calls="<<capture.validationReads<<" osQueries="<<capture.validationQueries<<" cacheHits="<<capture.validationHits<<" status="<<capture.status<<"}";
	metric("estimatedResidentMiB", _residentMiB);
	const auto cpu = _textureWorker.GetStats();
	const auto defs = _definitionWorker.GetStats();
	std::size_t cache = 0;
	for (const auto &[key, c] : _textureCache)
		cache += c.bytes;
	out << " resources{peakMiB=" << _residentPeakBytes / 1048576.0 << " cacheMiB=" << cache / 1048576.0
		<< " cpuReadyMiB=" << cpu.bytes / 1048576.0 << " textureJobs=" << cpu.jobs << " definitionJobs=" << defs.jobs
		<< " budgetMiB="<<GetRuntimeSettings().residentBudgetMiB<<" readCache="<<GetRuntimeSettings().lightingReadCache
		<< " materialStatus="<<_materialScene.status<<" materialMiB="<<_materialScene.bytes/1048576.0
		<< " stagedInstances=" << _pendingOwned.size() << " sceneMiB=" << _sceneBytes / 1048576.0

		<< " sceneAttempts=" << _sceneCaptureAttempts << " sceneCopies=" << _sceneCopyCount
		<< " sceneFailures=" << _sceneCaptureFailures << " sceneThrottled=" << _sceneCaptureThrottled
		<< " materialCopies=" << _materialCopyCount << " materialCopyFailures=" << _materialCopyFailures << '}';
	return out.str();
}
void Renderer::TickDiagnosticProfiling()
{
	// TickTime already holds _mutex. Never call the public locking API here.
	if(!_pipelineReady && !_diagnosticCapture.owned && !_diagnosticCapture.requested)return;
	const bool request=_materialDiagnostics.Snapshot().control.profile;
	const double now=std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	const auto action=_diagnosticCapture.Update(request,_gpuProfiler.Enabled(),now);
	using Action=DiagnosticCapture::Action;
	if(action==Action::Start) {
		SetProfilingEnabledLocked(true);
		REX::INFO("perf capture: start 30s; overlay scopes; epoch counters, recent-256 timings (not total game FPS); no visual changes");
	} else if(action==Action::Busy) {
		REX::INFO("perf capture: existing API capture left untouched; no diagnostic ownership");
	} else if(action==Action::Sample || action==Action::Stop) {
		_gpuProfiler.PollReady(_context.Get()); // DONOTFLUSH only, never wait
		REX::INFO("perf capture: {} camera={} target={}x{} NV={} rolling-256 timings / epoch counters {}",
			action==Action::Stop?"end":"sample",GetEngineCameraState(),_lastWidth,_lastHeight,_nvSubmitted,ProfilingStatsLocked());
		if(action==Action::Stop)SetProfilingEnabledLocked(false);
	}
}
} // namespace ovl

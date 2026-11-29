#include "Renderer.h"
#include <sstream>
#include <iomanip>

namespace ovl
{
void Renderer::SetProfilingEnabled(bool enabled)
{
	std::scoped_lock lock(_mutex);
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
	}
}
std::string Renderer::GetProfilingStats() const
{
	std::scoped_lock lock(_mutex);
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
	metric("estimatedResidentMiB", _residentMiB);
	const auto cpu = _textureWorker.GetStats();
	const auto defs = _definitionWorker.GetStats();
	std::size_t cache = 0;
	for (const auto &[key, c] : _textureCache)
		cache += c.bytes;
	out << " resources{peakMiB=" << _residentPeakBytes / 1048576.0 << " cacheMiB=" << cache / 1048576.0
		<< " cpuReadyMiB=" << cpu.bytes / 1048576.0 << " textureJobs=" << cpu.jobs << " definitionJobs=" << defs.jobs
		<< " stagedInstances=" << _pendingOwned.size() << " sceneMiB=" << _sceneBytes / 1048576.0

		<< " sceneAttempts=" << _sceneCaptureAttempts << " sceneCopies=" << _sceneCopyCount
		<< " sceneFailures=" << _sceneCaptureFailures << " sceneThrottled=" << _sceneCaptureThrottled << '}';
	return out.str();
}
} // namespace ovl

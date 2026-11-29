#include "Renderer.h"
#include <sstream>

namespace ovl
{
const RenderOverlay *Renderer::FindInstance(const std::string &owner, std::int32_t handle) const
{
	if (owner.empty() || handle <= 0)
		return nullptr;
	for (const auto &o : _overlays)
		if (o.handle == handle && o.owner == owner)
			return &o;
	return nullptr;
}
void Renderer::SortOverlays()
{
	std::stable_sort(_overlays.begin(), _overlays.end(),
					 [](const auto &a, const auto &b)
					 {
						 if (!a.handle || !b.handle)
							 return a.handle < b.handle;
						 if (a.drawOrder != b.drawOrder)
							 return a.drawOrder < b.drawOrder;
						 return a.handle < b.handle;
					 });
}
bool Renderer::SetInstanceOrder(const std::string &owner, std::int32_t handle, int order)
{
	std::scoped_lock lock(_mutex);
	auto *o = FindInstance(owner, handle);
	if (!o)
		return false;
	o->drawOrder = order;
	SortOverlays();
	return true;
}
int Renderer::GetInstanceOrder(const std::string &owner, std::int32_t handle) const
{
	std::scoped_lock lock(_mutex);
	const auto *o = FindInstance(owner, handle);
	return o ? o->drawOrder : 0;
}
bool Renderer::ReloadInstance(const std::string &owner, std::int32_t handle, const std::string &path)
{
	std::scoped_lock lock(_mutex);
	auto *o = FindInstance(owner, handle);
	if (!o || _renderFaulted)
		return false;
	const std::string requested = path.empty() ? o->requestedPath : path;
	if (requested.empty() || requested.size() > 4096 ||
		std::any_of(requested.begin(), requested.end(), [](unsigned char c) { return c < 32; }))
	{
		o->lastError = "invalid definition path";
		return false;
	}
	_definitionWorker.Retire(o->definitionTicket);
	std::erase_if(_pendingOwned, [=](const auto &p) { return p.handle == handle; });
	o->requestedPath = requested;
	o->lastError.clear();
	o->definitionTicket = _definitionWorker.Request(requested);
	o->reloadState = o->definitionTicket ? "parsing" : "failed";
	if (!o->definitionTicket)
		o->lastError = "definition worker is full or unavailable";
	_texturesLoaded = false;
	PruneTextureRequests();
	return o->definitionTicket != 0;
}
void Renderer::PollDefinitionReloads()
{
	for (auto &o : _overlays)
		if (o.handle > 0 && o.definitionTicket)
		{
			const auto ticket = o.definitionTicket;
			auto result = _definitionWorker.Peek(ticket);
			if (!result)
			{
				if (!_definitionWorker.Contains(ticket))
				{
					o.definitionTicket = 0;
					o.reloadState = "failed";
					o.lastError = "definition worker lost request";
				}
				continue;
			}
			o.definitionTicket = 0;
			if (!result->error.empty())
			{
				o.lastError = result->error;
				o.reloadState = "failed";
			}
			else
			{
				auto candidate = StageOverlay(result->definition);
				candidate.handle = o.handle;
				candidate.owner = o.owner;
				_pendingOwned.push_back(std::move(candidate));
				o.reloadState = "preparing";
				_texturesLoaded = false;
			}
			_definitionWorker.Retire(ticket);
		}
	// Upload/pruning eligibility reads the live instance directly. Never use
	// the candidate's default visibility/fade as a stale control snapshot.
}
void Renderer::CommitInstanceReloads()
{
	for (auto it = _pendingOwned.begin(); it != _pendingOwned.end();)
	{
		auto *o = FindInstance(it->owner, it->handle);
		if (!o)
		{
			it = _pendingOwned.erase(it);
			continue;
		}
		const bool failed =
			std::any_of(it->layers.begin(), it->layers.end(), [](const auto &l) { return l.retry.Exhausted(); });
		if (failed || (it->active && o->autoLightOverride && o->environmentLighting.enabled &&
					   !it->definition.environmentLighting.configured))
		{
			o->reloadState = "failed";
			o->lastError =
				failed ? it->lastError : "replacement removes calibration required by scripted automatic lighting";
			it = _pendingOwned.erase(it);
			continue;
		}
		if (!it->active)
		{
			++it;
			continue;
		}
		// Transfer definition/resources only. Ownership, draw order, visibility,
		// current fade, parameters, breathing and water are live script/runtime state.
		for (std::size_t i = 0; i < it->layers.size() && i < o->layers.size(); ++i)
		{
			const auto &old = o->layers[i];
			auto &next = it->layers[i];
			if (old.definition.texture == next.definition.texture &&
				old.definition.opacityTimeline == next.definition.opacityTimeline)
				next.timelineTime = old.timelineTime;
		}
		if (!(o->definition.motion == it->definition.motion))
			o->motion.Reset();
		for (auto &[name, motion] : it->groupMotion)
		{
			const auto profile = o->definition.motionGroups.find(name);
			if (profile != o->definition.motionGroups.end() && profile->second == it->definition.motionGroups.at(name))
				motion = o->groupMotion.at(name);
		}
		for (int i = 0; i < 2; ++i)
			if (!o->lightOverride[i])
				o->interiorLighting.lights[i].Set(it->definition.interiorLighting.lights[i].color);
		if (!o->ambientOverride)
			o->interiorLighting.ambient.Set(it->definition.interiorLighting.ambient);
		if (!o->autoLightOverride)
			o->environmentLighting.enabled = it->definition.environmentLighting.enabled;
		o->environmentLighting.missingSeconds = 0;
		o->definition = std::move(it->definition);
		o->layers = std::move(it->layers);
		o->groupMotion = std::move(it->groupMotion);
		o->active = true;
		o->lastError.clear();
		o->reloadState = "idle";
		o->requestedPath = o->definition.sourcePath;
		REX::INFO("instance {} definition committed atomically; owner '{}'", o->handle, o->owner);
		it = _pendingOwned.erase(it);
	}
}
std::string Renderer::GetInstancePath(const std::string &owner, std::int32_t handle) const
{
	std::scoped_lock lock(_mutex);
	const auto *o = FindInstance(owner, handle);
	return o ? o->definition.sourcePath : "";
}
std::string Renderer::GetInstanceRequestedPath(const std::string &owner, std::int32_t handle) const
{
	std::scoped_lock lock(_mutex);
	const auto *o = FindInstance(owner, handle);
	return o ? o->requestedPath : "";
}
std::string Renderer::GetInstanceReloadState(const std::string &owner, std::int32_t handle) const
{
	std::scoped_lock lock(_mutex);
	const auto *o = FindInstance(owner, handle);
	return o ? o->reloadState : "invalid";
}
std::string Renderer::GetInstanceLastError(const std::string &owner, std::int32_t handle) const
{
	std::scoped_lock lock(_mutex);
	const auto *o = FindInstance(owner, handle);
	return o ? o->lastError : "invalid instance";
}
std::string Renderer::DescribeInstance(const std::string &owner, std::int32_t handle) const
{
	std::scoped_lock lock(_mutex);
	const auto *o = FindInstance(owner, handle);
	if (!o)
		return "invalid";
	std::size_t ready = 0;
	for (const auto &l : o->layers)
		ready += Drawable(l) ? 1 : 0;
	std::ostringstream out;
	out << "handle=" << handle << " owner=" << owner << " order=" << o->drawOrder << " visible=" << o->visible
		<< " faulted=" << _renderFaulted << " opacity=" << o->opacity.value << " target=" << o->opacity.target
		<< " active=" << o->active << " drawable=" << ready << '/' << o->layers.size()
		<< " resources=" << GetInstanceState(owner, handle) << " reload=" << o->reloadState
		<< " path=" << o->definition.sourcePath << " requested=" << o->requestedPath << " breath=" << o->breath.enabled
		<< " film=" << o->breath.film << " rain=" << o->rain.enabled << " exposure=" << o->rain.exposure
		<< " wet=" << o->rain.wetness << " error=" << o->lastError;
	return out.str();
}
void Renderer::DisableRendering()
{
	std::scoped_lock lock(_mutex);
	_renderFaulted = true;
	RevokeNVReplacementDrawn();
	ResetMovementInputs(false); // invalidate outstanding game-task publications
	_definitionWorker.CancelAll();
	_pendingOwned.clear();
	_textureWorker.CancelAll();
	_textureRequests.clear();
	_lastError = "rendering disabled after native draw exception; requires session reset";
	for (auto &o : _overlays)
		if (o.handle > 0)
		{
			o.definitionTicket = 0;
			o.lastError = _lastError;
			if (o.reloadState == "parsing" || o.reloadState == "preparing")
				o.reloadState = "failed";
		}
}
} // namespace ovl

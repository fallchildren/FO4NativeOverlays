#pragma once
#include "DefinitionIO.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace ovl
{
struct PreparedDefinition
{
	OverlayDefinition definition;
	std::string error;
};
// No engine, D3D or callbacks into rendering. One bounded read/parse at a time;
// immutable results remain owned by monotonically numbered live tickets.
class DefinitionWorker
{
  public:
	using Backend = std::function<PreparedDefinition(const std::string &)>;
	static constexpr std::size_t kMaxJobs = 16;
	explicit DefinitionWorker(Backend backend = {}) : _backend(std::move(backend)) {}
	~DefinitionWorker() { Stop(); }
	DefinitionWorker(const DefinitionWorker &) = delete;
	DefinitionWorker &operator=(const DefinitionWorker &) = delete;
	std::uint64_t Request(std::string path)
	{
		std::scoped_lock lock(_mutex);
		if (_stop || _live.size() >= kMaxJobs || _serial == std::numeric_limits<std::uint64_t>::max())
			return 0;
		try
		{
			if (!_thread.joinable())
				_thread = std::thread([this] { Run(); });
			const auto ticket = ++_serial;
			_jobs.push_back({ticket, std::move(path)});
			try
			{
				_live.insert(ticket);
			}
			catch (...)
			{
				_jobs.pop_back();
				throw;
			}
			_wake.notify_one();
			return ticket;
		}
		catch (const std::exception &)
		{
			return 0;
		}
	}
	std::shared_ptr<const PreparedDefinition> Peek(std::uint64_t ticket) const
	{
		std::scoped_lock lock(_mutex);
		auto it = _ready.find(ticket);
		return it == _ready.end() ? nullptr : it->second;
	}
	bool Contains(std::uint64_t ticket) const
	{
		std::scoped_lock lock(_mutex);
		return _live.contains(ticket);
	}
	void Retire(std::uint64_t ticket)
	{
		std::scoped_lock lock(_mutex);
		_live.erase(ticket);
		_ready.erase(ticket);
		std::erase_if(_jobs, [=](const Job &j) { return j.ticket == ticket; });
	}
	void CancelAll()
	{
		std::scoped_lock lock(_mutex);
		_jobs.clear();
		_live.clear();
		_ready.clear();
	}
	struct Stats
	{
		std::size_t jobs{}, ready{};
		bool inFlight{};
	};
	Stats GetStats() const
	{
		std::scoped_lock lock(_mutex);
		return {_live.size(), _ready.size(), _inFlight};
	}
	void Stop()
	{
		// Only the owner calls Stop/destruct; cancellation and request may race it.
		{
			std::scoped_lock lock(_mutex);
			_stop = true;
			_jobs.clear();
			_live.clear();
			_ready.clear();
		}
		_wake.notify_all();
		if (_thread.joinable())
			_thread.join();
	}

  private:
	struct Job
	{
		std::uint64_t ticket;
		std::string path;
	};
	void Run()
	{
		for (;;)
		{
			Job job;
			{
				std::unique_lock lock(_mutex);
				_wake.wait(lock, [&] { return _stop || !_jobs.empty(); });
				if (_stop)
					return;
				job = std::move(_jobs.front());
				_jobs.pop_front();
				_inFlight = true;
			}
			std::shared_ptr<PreparedDefinition> result;
			try
			{
				result = std::make_shared<PreparedDefinition>();
				if (_backend)
					*result = _backend(job.path);
				else
					ReadDefinitionFile(job.path, result->definition, result->error);
			}
			catch (const std::exception &e)
			{
				if (result)
				{
					result->definition = {};
					result->error = e.what();
				}
			}
			catch (...)
			{
				if (result)
				{
					result->definition = {};
					result->error = "definition worker exception";
				}
			}
			{
				std::scoped_lock lock(_mutex);
				_inFlight = false;
				if (!_stop && _live.contains(job.ticket))
				{
					// An allocation failure cannot terminate the worker or publish success.
					if (!result)
					{
						_live.erase(job.ticket);
						continue;
					}
					try
					{
						_ready.emplace(job.ticket, std::move(result));
					}
					catch (...)
					{
						_live.erase(job.ticket);
					}
				}
			}
		}
	}
	Backend _backend;
	mutable std::mutex _mutex;
	std::condition_variable _wake;
	std::deque<Job> _jobs;
	std::unordered_set<std::uint64_t> _live;
	std::unordered_map<std::uint64_t, std::shared_ptr<const PreparedDefinition>> _ready;
	std::thread _thread;
	std::uint64_t _serial{};
	bool _stop{}, _inFlight{};
};
} // namespace ovl

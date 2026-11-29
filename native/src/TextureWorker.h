#pragma once
#include "TextureWork.h"
#include <condition_variable>
#include <deque>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace ovl
{
struct PreparedTexture
{
	std::vector<std::uint8_t> data;
	DDSInfo info;
	std::filesystem::file_time_type stamp{};
	std::string error;
	bool unchanged{};
};
// One lazy worker, bounded queue and result memory. Only CPU data crosses the
// boundary. Renderer owns all tickets and all D3D work; worker never calls back.
class TextureWorker
{
  public:
	static constexpr std::size_t maxJobs = 64, maxFileBytes = 64 * 1024 * 1024,
								 maxReadyBytes = 64 * 1024 * 1024;
	// Optional CPU backend allows deterministic race/cancellation testing.
	using Backend = std::function<std::shared_ptr<PreparedTexture>(const std::string &)>;
	explicit TextureWorker(Backend backend = {}) : _backend(std::move(backend)) {}
	~TextureWorker() { Stop(); }
	void Stop()
	{
		{
			std::lock_guard lock(_mutex);
			_stop = true;
			_jobs.clear();
			_live.clear();
			_ready.clear();
			_readyBytes = 0;
		}
		_wake.notify_all();
		if (_thread.joinable())
			_thread.join();
	}
	std::uint64_t Request(const std::string &path, bool hasStamp = false,
						  std::filesystem::file_time_type stamp = {})
	{
		std::lock_guard lock(_mutex);
		if (_stop || _live.size() >= maxJobs)
			return 0;
		if (!_thread.joinable())
		{
			try
			{
				_thread = std::thread([this] { Run(); });
			}
			catch (const std::system_error &)
			{
				return 0;
			}
		}
		const auto id = ++_serial;
		_live.insert(id);
		_jobs.push_back({id, path, hasStamp, stamp});
		_wake.notify_all();
		return id;
	}
	std::shared_ptr<const PreparedTexture> Peek(std::uint64_t id) const
	{
		std::lock_guard lock(_mutex);
		const auto it = _ready.find(id);
		return it == _ready.end() ? nullptr : it->second;
	}
	void Retire(std::uint64_t id)
	{
		std::lock_guard lock(_mutex);
		_live.erase(id);
		if (auto it = _ready.find(id); it != _ready.end())
		{
			_readyBytes -= it->second->data.size();
			_ready.erase(it);
		}
		std::erase_if(_jobs, [id](const auto &j) { return j.id == id; });
		_wake.notify_all();
	}
	void CancelAll()
	{
		std::lock_guard lock(_mutex);
		_live.clear();
		_jobs.clear();
		_ready.clear();
		_readyBytes = 0;
		_wake.notify_all();
	}
	struct Stats
	{
		std::size_t jobs{}, ready{}, bytes{};
	};
	Stats GetStats() const
	{
		std::lock_guard lock(_mutex);
		return {_live.size(), _ready.size(), _readyBytes};
	}

  private:
	struct Job
	{
		std::uint64_t id;
		std::string path;
		bool hasStamp;
		std::filesystem::file_time_type stamp;
	};
	static std::shared_ptr<PreparedTexture> Prepare(const Job &job)
	{
		auto result = std::make_shared<PreparedTexture>();
		try
		{
			std::error_code ec;
			result->stamp = std::filesystem::last_write_time(job.path, ec);
			if (ec)
			{
				result->error = "cannot stat DDS: " + ec.message();
				return result;
			}
			if (job.hasStamp && result->stamp == job.stamp)
			{
				result->unchanged = true;
				return result;
			}
			const auto size = std::filesystem::file_size(job.path, ec);
			if (ec || size < 128 || size > maxFileBytes)
			{
				result->error = "DDS file size outside 128 bytes..64 MiB";
				return result;
			}
			std::ifstream file(job.path, std::ios::binary);
			if (!file)
			{
				result->error = "cannot open DDS";
				return result;
			}
			result->data.resize(static_cast<std::size_t>(size));
			if (!file.read(reinterpret_cast<char *>(result->data.data()), static_cast<std::streamsize>(size)))
			{
				result->error = "short DDS read";
				std::vector<std::uint8_t>{}.swap(result->data);
				return result;
			}
			const auto after = std::filesystem::last_write_time(job.path, ec);
			if (ec || after != result->stamp)
			{
				result->error = "DDS changed during preparation";
				std::vector<std::uint8_t>{}.swap(result->data);
				return result;
			}
			if (!InspectDDS(result->data, result->info, result->error))
				std::vector<std::uint8_t>{}.swap(result->data);
		}
		catch (const std::exception &e)
		{
			result->error = e.what();
			std::vector<std::uint8_t>{}.swap(result->data);
		}
		return result;
	}
	void Run()
	{
		for (;;)
		{
			Job job;
			{
				std::unique_lock lock(_mutex);
				_wake.wait(lock, [&] { return _stop || (!_jobs.empty() && _readyBytes < maxReadyBytes); });
				if (_stop)
					return;
				job = std::move(_jobs.front());
				_jobs.pop_front();
			}
			std::shared_ptr<PreparedTexture> result;
			try
			{
				result = _backend ? _backend(job.path) : Prepare(job);
			}
			catch (const std::exception &e)
			{
				result = std::make_shared<PreparedTexture>();
				result->error = e.what();
			}
			if (!result)
			{
				result = std::make_shared<PreparedTexture>();
				result->error = "CPU texture backend returned no result";
			}
			if (result->data.size() > maxReadyBytes)
			{
				std::vector<std::uint8_t>{}.swap(result->data);
				result->error = "CPU texture result exceeds memory limit";
			}
			{
				std::unique_lock lock(_mutex);
				// One in-flight read (<=64 MiB) in addition to <=64 MiB published results.
				_wake.wait(lock,
						   [&]
						   {
							   return _stop || !_live.contains(job.id) ||
									  result->data.size() <= maxReadyBytes - _readyBytes;
						   });
				if (_stop)
					return;
				if (_live.contains(job.id))
				{
					_readyBytes += result->data.size();
					_ready.emplace(job.id, std::move(result));
				}
			}
		}
	}
	const Backend _backend;
	mutable std::mutex _mutex;
	std::condition_variable _wake;
	std::thread _thread;
	bool _stop{};
	std::uint64_t _serial{};
	std::deque<Job> _jobs;
	std::unordered_set<std::uint64_t> _live;
	std::unordered_map<std::uint64_t, std::shared_ptr<PreparedTexture>> _ready;
	std::size_t _readyBytes{};
};
} // namespace ovl

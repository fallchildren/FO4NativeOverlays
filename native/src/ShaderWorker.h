#pragma once
// CPU-only shader preparation. No device, immediate context or engine access.
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace ovl {
struct PreparedShaders {
    std::string source, error, glowError, haloError, artworkError;
    std::vector<std::uint8_t> vertex, pixel, glow, glowMask, halo, artwork;
    double sourceMs{}, vertexMs{}, pixelMs{}, glowMs{}, haloMs{}, artworkMs{};
    bool fallback{},cacheEnabled{};
    unsigned cacheHits{},cacheMisses{},cacheRejected{},cacheWriteFailures{};
    double cacheMs{};
};
PreparedShaders CompileOverlayShaders();

// One in-flight compile and one coalesced latest request. Invalidation never
// waits for the compiler; an obsolete result cannot replace the latest ticket.
class ShaderWorker {
public:
    using Backend = std::function<PreparedShaders()>;
    explicit ShaderWorker(Backend backend) : _backend(std::move(backend)) {}
    ~ShaderWorker() { Stop(); }
    ShaderWorker(const ShaderWorker&) = delete;
    ShaderWorker& operator=(const ShaderWorker&) = delete;
    struct Snapshot {
        bool ready{};
        std::shared_ptr<const PreparedShaders> result;
    };
    std::uint64_t Request() {
        std::lock_guard lock(_mutex);
        if (_stop || _ticket == std::numeric_limits<std::uint64_t>::max()) return 0;
        if (!_thread.joinable()) {
            try { _thread = std::thread([this] { Run(); }); }
            catch (const std::system_error&) { return 0; }
        }
        ++_ticket;
        _wanted = _pending = true;
        _completed = false;
        _ready.reset();
        _wake.notify_one();
        return _ticket;
    }
    Snapshot Peek(std::uint64_t ticket) const {
        std::lock_guard lock(_mutex);
        return ticket && ticket == _ticket && _wanted ? Snapshot{_completed, _ready} : Snapshot{};
    }
    void Cancel() {
        std::lock_guard lock(_mutex);
        _wanted = _pending = _completed = false;
        _ready.reset();
    }
    void Stop() {
        {
            std::lock_guard lock(_mutex);
            _stop = true;
            _wanted = _pending = _completed = false;
            _ready.reset();
        }
        _wake.notify_all();
        if (_thread.joinable()) _thread.join();
    }
private:
    void Run() {
        for (;;) {
            std::uint64_t ticket{};
            {
                std::unique_lock lock(_mutex);
                _wake.wait(lock, [this] { return _stop || _pending; });
                if (_stop) return;
                ticket = _ticket;
                _pending = false;
            }
            std::shared_ptr<PreparedShaders> result;
            try {
                result = std::make_shared<PreparedShaders>();
                *result = _backend();
            } catch (const std::exception& e) {
                if (result) {
                    try { result->error = e.what(); }
                    catch (...) { result.reset(); }
                }
            } catch (...) {
                if (result) {
                    try { result->error = "shader preparation exception"; }
                    catch (...) { result.reset(); }
                }
            }
            {
                std::lock_guard lock(_mutex);
                if (!_stop && _wanted && ticket == _ticket) {
                    _ready = std::move(result);
                    _completed = true; // null result reports allocation failure, not endless pending
                }
            }
        }
    }
    const Backend _backend;
    mutable std::mutex _mutex;
    std::condition_variable _wake;
    std::thread _thread;
    bool _stop{}, _wanted{}, _pending{}, _completed{};
    std::uint64_t _ticket{};
    std::shared_ptr<const PreparedShaders> _ready;
};
} // namespace ovl

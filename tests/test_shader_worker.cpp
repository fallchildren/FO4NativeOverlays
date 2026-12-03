#include "../native/src/ShaderWorker.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>

namespace {
using namespace std::chrono_literals;
unsigned checks{};
void Check(bool ok, const char* what) {
    ++checks;
    if (!ok) { std::fprintf(stderr,"FAIL: %s\n",what); std::exit(1); }
}
struct CompilerGate {
    std::mutex mutex;
    std::condition_variable wake;
    unsigned calls{}, released{};
    bool timedOut{};
    ovl::PreparedShaders Compile() {
        std::unique_lock lock(mutex);
        const auto call = ++calls;
        wake.notify_all();
        if (!wake.wait_for(lock,5s,[&] { return released >= call; })) timedOut = true;
        ovl::PreparedShaders result;
        result.source = std::to_string(call);
        result.vertex = {static_cast<std::uint8_t>(call),1};
        result.pixel = {static_cast<std::uint8_t>(call),2};
        return result;
    }
    void Entered(unsigned call) {
        std::unique_lock lock(mutex);
        Check(wake.wait_for(lock,5s,[&] { return calls >= call; }),"compiler started");
    }
    void Release(unsigned call) {
        std::lock_guard lock(mutex);
        released = call;
        wake.notify_all();
    }
};
ovl::ShaderWorker::Snapshot Ready(ovl::ShaderWorker& worker,std::uint64_t ticket) {
    const auto deadline = std::chrono::steady_clock::now()+5s;
    do {
        auto snapshot = worker.Peek(ticket);
        if (snapshot.ready) return snapshot;
        std::this_thread::sleep_for(1ms);
    } while (std::chrono::steady_clock::now() < deadline);
    Check(false,"worker publishes completion");
    return {};
}
}
int main() {
    CompilerGate gate;
    ovl::ShaderWorker worker([&] { return gate.Compile(); });
    const auto first = worker.Request();
    Check(first != 0,"request returns a ticket");
    gate.Entered(1);
    Check(!worker.Peek(first).ready,"pending compile does not wait or report failure");
    Check(!worker.Peek(0).ready,"invalid ticket is not ready");
    auto latest = first;
    for (unsigned i=0;i<128;++i) {
        const auto next = worker.Request();
        Check(next > latest,"replacement tickets are monotonic");
        latest = next;
    }
    Check(!worker.Peek(first).ready,"superseded ticket is hidden");
    gate.Release(1);
    gate.Entered(2);
    Check(!worker.Peek(latest).ready,"obsolete compile cannot publish as latest");
    gate.Release(2);
    const auto complete = Ready(worker,latest);
    Check(complete.result && complete.result->error.empty(),"successful compile published");
    Check(complete.result->source == "2","queued edits coalesce to one latest compile");
    Check(complete.result->vertex == std::vector<std::uint8_t>({2,1}) &&
        complete.result->pixel == std::vector<std::uint8_t>({2,2}),"both stages remain one immutable result");
    const auto cancelled = worker.Request();
    gate.Entered(3);
    worker.Cancel();
    Check(!worker.Peek(cancelled).ready,"cancel returns while compiler is blocked");
    gate.Release(3);
    const auto replacement = worker.Request();
    gate.Entered(4);
    Check(!worker.Peek(replacement).ready,"cancelled completion cannot publish into replacement");
    gate.Release(4);
    Check(Ready(worker,replacement).result->source == "4","replacement after cancellation succeeds");
    Check(complete.result->source == "2","held completed result survives replacement");
    worker.Stop();
    worker.Stop();
    Check(worker.Request() == 0,"stopped worker rejects new work");
    Check(!worker.Peek(replacement).ready,"stop retires its result");
    {
        std::lock_guard lock(gate.mutex);
        Check(gate.calls == 4 && !gate.timedOut,"single flight and coalescing held without blocking caller");
    }
    std::atomic<unsigned> failures{};
    ovl::ShaderWorker failing([&]() -> ovl::PreparedShaders {
        ++failures;
        throw std::runtime_error("intentional compiler failure");
    });
    const auto failed = failing.Request();
    const auto error = Ready(failing,failed);
    Check(error.result && error.result->error == "intentional compiler failure","compiler exception reported");
    Check(error.result->vertex.empty() && error.result->pixel.empty(),"failure provides no GPU payload");
    for (unsigned i=0;i<256;++i) Check(failing.Peek(failed).ready,"failed result remains observable without retry");
    Check(failures == 1,"polling failure does not recompile every frame");
    failing.Stop();
    ovl::ShaderWorker unknown([]() -> ovl::PreparedShaders { throw 7; });
    const auto unknownTicket = unknown.Request();
    Check(Ready(unknown,unknownTicket).result->error == "shader preparation exception","unknown exception reported");
    unknown.Stop();
    std::printf("shader worker: %u checks, 0 failures\n",checks);
}

#pragma once
#include <filesystem>

namespace ovl {
// Failed initialization must not synchronously recompile on every render frame.
// Track inputs captured BEFORE the attempt, so edits during an attempt retry.
struct PipelineInputs {
    std::filesystem::file_time_type shader{}, cube{};
    bool shaderAvailable{}, cubeAvailable{};
    bool operator==(const PipelineInputs&) const = default;
};
class PipelineRetry {
public:
    bool Allow(const PipelineInputs& inputs) const { return !_failed || !(inputs == _inputs); }
    void Fail(const PipelineInputs& inputs) { _inputs = inputs; _failed = true; }
    void Reset() { _failed = false; }
private:
    PipelineInputs _inputs{};
    bool _failed{};
};
class PipelineAttempt {
public:
    PipelineAttempt(PipelineRetry& retry, PipelineInputs inputs) : _retry(retry), _inputs(inputs) {}
    ~PipelineAttempt() { if (!_success) _retry.Fail(_inputs); }
    void Success() { _success = true; _retry.Reset(); }
    PipelineAttempt(const PipelineAttempt&) = delete;
    PipelineAttempt& operator=(const PipelineAttempt&) = delete;
private:
    PipelineRetry& _retry;
    PipelineInputs _inputs;
    bool _success{};
};
}

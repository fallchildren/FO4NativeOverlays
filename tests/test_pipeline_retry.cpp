#include "../native/src/PipelineRetry.h"
#include <cassert>
#include <chrono>
#include <iostream>
int main() {
    ovl::PipelineRetry gate;
    ovl::PipelineInputs initial{};
    assert(gate.Allow(initial));
    { ovl::PipelineAttempt failed(gate, initial); }
    for(int frame=0;frame<10000;++frame) assert(!gate.Allow(initial));
    auto cube=initial;cube.cubeAvailable=true;
    assert(gate.Allow(cube));
    { ovl::PipelineAttempt failed(gate,cube); }
    assert(!gate.Allow(cube));
    auto edited=cube;edited.cube+=std::chrono::seconds(1);
    assert(gate.Allow(edited));
    { ovl::PipelineAttempt failed(gate,edited); }
    auto shader=edited;shader.shaderAvailable=true;
    assert(gate.Allow(shader));
    { ovl::PipelineAttempt success(gate,shader);success.Success(); }
    assert(gate.Allow(shader));
    gate.Fail(shader);gate.Reset();assert(gate.Allow(shader));
    gate.Fail(shader);auto missing=shader;missing.cubeAvailable=false;
    assert(gate.Allow(missing));
    // An input edited while an attempt is running must remain eligible.
    { ovl::PipelineAttempt failed(gate,initial); }
    assert(gate.Allow(edited));
    std::cout << "pipeline retry: failure latch, input edits, success and explicit reset passed\n";
}

#include "Startup.h"
#include <core/GenerationTurn.h>
#include <iostream>

using namespace interop;
using namespace nanshe::core;
namespace {
CapSample roomy(Id time) {
    CapSample h;
    h.sampled_at_ms = time;
    h.cpu_threads = 8;
    h.ram_available = Id{2} << 30;
    h.ram_total = Id{4} << 30;
    return h;
}
CapSample low(Id time) {
    auto h = roomy(time);
    h.ram_available = 42;
    return h;
}
GenerationResult cannotFit() {
    GenerationResult r;
    r.outcome = TurnOutcome::Refused;
    r.stop = StopReason::AdmissionRefused;
    r.failure = InferenceFailureCode::ContextLimit;
    return r;
}
} // namespace
void serviceTests() {
    auto p = options("qwen4", {"--threads=2", "--model-mib=1", "--tokens=2048", "--gpu-layers=0"});
    const auto args = options("qwen4", p.arguments(false));
    require(args.threads == 2 && args.tokens == 2048 && args.qwen && args.modelMiB == 1 && !args.gpuLayers);
    auto load = admitWeights(p, 1 << 20, roomy(100), 100);
    require(load.admit && load.threads <= 2 && load.threads > 0);
    require(!admitWeights(p, (1 << 20) + 1, roomy(100), 100).admit);
    require(!admitWeights(p, 1, low(100), 100).admit);
    require(!admitWeights(p, 1, roomy(100), 2101).admit);
    require(!admitWeights(p, 1, {}, 100).admit);
    auto gpu = options("granite", {"--gpu-layers=12"});
    auto h = roomy(10);
    h.vram_free = 1;
    require(!admitWeights(gpu, 100, h, 10).admit && !resources(gpu).allow_cpu_fallback);
    Pressure pressure(p);
    require(!pressure.poll(100, roomy) && !pressure.poll(349, low) && pressure.poll(350, low) &&
            pressure.poll(700, roomy));
    std::cout << "PASS weight budget, stale/unknown/low memory, GPU refusal, throttled sticky pressure\n";

    auto device = roomy(10);
    device.vram_free = 1;
    require(attempt([&] { reserve(gpu, {100, 200, 2048}, device, 10); }) == Start::DeviceBudget);
    const auto budget = options("granite", {"--ram-mib=66", "--load-ms=115", "--model-mib=1"});
    const auto roundtrip = options("granite", budget.arguments(false));
    require(roundtrip.loadMs == 115 && roundtrip.ramMiB == 66);
    auto admission = [&](Footprint f, CapSample sample) {
        return attempt([&] { reserve(budget, f, sample, 10000); });
    };
    constexpr Id mb = 1 << 20;
    require(admission({mb, mb, 2048}, roomy(10000)) == Start::Ready);
    require(admission({mb + 1, mb, 2048}, roomy(10000)) == Start::Weights);
    require(admission({mb, mb + 1, 2048}, roomy(10000)) == Start::Reservation);
    require(admission({mb, UINT64_MAX, 2048}, roomy(10000)) == Start::Reservation);
    require(admission({mb, mb, 2048}, low(10000)) == Start::Pressure);
    require(admission({mb, mb, 2048}, {}) == Start::Telemetry);
    require(admission({mb, mb, 2048}, roomy(7999)) == Start::Telemetry);
    auto tight = roomy(10000);
    tight.ram_available = ram_reserve(tight, resources(budget)) + 66 * mb - 1;
    require(admission({mb, mb, 2048}, tight) == Start::Reservation);
    require(attempt([] { Startup{0, {}}.check(); }) == Start::Timeout);
    require(attempt([] { Startup{0, [] { return true; }}.check(); }) == Start::Cancelled);
    require(attempt([] { throw std::bad_alloc(); }) == Start::Allocation);
    require(attempt([] { throw 1; }) == Start::Internal);
    for (const auto &arg :
         {"--load-ms=0", "--load-ms=120001", "--ram-mib=0", "--ram-mib=0001", "--ram-mib=4294967296"}) {
        require(attempt([&] { options("granite", {arg}); }) == Start::Internal);
    }
    require(attempt([] { options("granite", {"--load-ms=1", "--load-ms=1"}); }) == Start::Internal);
    std::cout << "PASS startup budget boundaries, headroom, overflow, telemetry, deadline, cancellation, "
                 "allocation exception and invalid settings\n";
    const std::vector<PairText> prior = {{"old\nline", "old reply"}, {"new", "new reply"}};
    TypedTurnOptions opts;
    unsigned calls = 0;
    auto probe = [&](const std::string &s, const auto &) {
        require(s.find("Current user: question") != std::string::npos);
        require((s.find("old\\nline") != std::string::npos) == (calls == 0));
        require((s.find("new reply") != std::string::npos) == (calls < 2));
        ++calls;
        return cannotFit();
    };
    auto result = boundedStage(prior, "question", opts, probe);
    require(calls == 3 && result.context_pairs_omitted == 2 && result.diagnostic == DiagnosticCode::BadInput);
    calls = 0;
    auto noReplay = [&](const auto &, const auto &) {
        auto r = cannotFit();
        ++calls;
        r.counters.sampled = 1;
        return r;
    };
    boundedStage(prior, "question", opts, noReplay);
    require(calls == 1);
    std::atomic<bool> cancel{true};
    opts.cancel = &cancel;
    require(boundedStage(prior, "question", opts, noReplay).stop == StopReason::Cancelled);
    cancel = false;
    opts.client_deadline_ms = 1;
    require(boundedStage(prior, "question", opts, noReplay).stop == StopReason::Deadline);
    opts.client_deadline_ms = 0;
    std::function<bool()> pressureNow = [] { return true; };
    opts.pressure = &pressureNow;
    require(boundedStage(prior, "question", opts, noReplay).stop == StopReason::ResourcePressure &&
            calls == 1);
    std::cout
        << "PASS whole-pair context retry, typed refusal, no replay after sampling, cancellation, deadline\n";

    GenerationResult answer;
    answer.outcome = TurnOutcome::Completed;
    answer.stop = StopReason::ModelEog;
    answer.check = StructureCheck::Passed;
    answer.body = "Willow [1] and [2]";
    answer.counters.body_bytes = static_cast<unsigned>(answer.body.size());
    require(citationMatches("Tree [1].") && !citationMatches("[10]") && !citationMatches("tree"));
    checkOutput(answer, true);
    require(answer.outcome == TurnOutcome::Partial && answer.check == StructureCheck::Invalid &&
            result_invariants_hold(answer));
    answer.body = "<|role";
    checkOutput(answer, false);
    require(answer.outcome == TurnOutcome::Failed && answer.body.empty() && result_invariants_hold(answer));
    std::cout << "PASS missing/foreign citation, unsafe output excluded\n";
}

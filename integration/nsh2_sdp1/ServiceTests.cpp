#include "Resources.h"
#include <core/GenerationTurn.h>
#include <core/InferencePlanner.h>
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
    {
        PlanInput in;
        in.input_tokens = 596;
        in.runtime_context = 2048;
        in.now_ms = 100;
        const PlannerPolicy policy{};
        require(plan_turn(in, policy).total_tokens == 256);
        in.resident_automatic = true;
        auto a = plan_turn(in, policy);
        require(a.admitted && a.available_tokens == 1436 && a.total_tokens == 1024 &&
                a.first_tokens == 384 && a.step_tokens == 384 && a.max_continuations == 2 &&
                a.deadline_ms == 60100);
        in.client_deadline_ms = 700;
        in.resource_token_ceiling = 64;
        require(plan_turn(in, policy).total_tokens == 64 && plan_turn(in, policy).deadline_ms == 700);
        in.resource_token_ceiling = 0;
        in.input_tokens = 1750;
        require(plan_turn(in, policy).total_tokens == 282);
        in.supported_context = 1766;
        require(!plan_turn(in, policy).admitted);
        in.supported_context = 0;
        in.input_tokens = 596;
        in.intent = TaskIntent::Explain;
        require(plan_turn(in, policy).total_tokens == 768);
    }
    {
        auto tuned = options("qwen4", {"--context=16384", "--tokens=8192", "--generation-ms=3600000"});
        auto copy = options("qwen4", tuned.arguments(false));
        require(copy.context == 16384 && copy.tokens == 8192 && copy.generationMs == 3600000);
        auto d = p1::TurnDeadlines::at_connect(100);
        copy.promptComplete(d,100,200);
        require(d.turn == 3600200 && d.accepted == 5200 && d.delivery == 3610200 &&
                d.receipt == 3625100 && d.settlement == d.delivery);
        d.settlement_trigger(300);
        d.sealed(400);
        d.final_written(500);
        require(d.settlement == 10300 && d.delivery == 10400 && d.receipt == 5500);
        d = p1::TurnDeadlines::at_connect(UINT64_MAX-10);
        copy.promptComplete(d,UINT64_MAX-10,UINT64_MAX-5);
        require(d.turn == UINT64_MAX && d.receipt == UINT64_MAX);
        for (const auto arg : {"--context=16640", "--context=4097", "--tokens=8193",
                               "--tokens=4294967296","--tokens=-1","--tokens=001"}) {
            require(attempt([&]{options("qwen4", {"--generation-ms=1000",arg});}) == Start::Internal);
        }
        for (const auto arg : {"--generation-ms=0","--generation-ms=999","--generation-ms=3600001",
                               "--generation-ms=4294967296","--context=4096","--tokens=8192"})
            require(attempt([&]{options("granite", {arg});}) == Start::Internal);
        HostUse u;
        u.host = roomy(100);
        u.rss = 1 << 20;
        Ledger ledger;
        ledger.choose(copy, u, {1 << 20, 1 << 20, 16384, 12}, 100);
        require(ledger.context == 16384 && ledger.cost.kv == (8u << 20));
        Ledger bad;
        require(attempt([&]{bad.choose(copy,u,{1 << 20, UINT64_MAX-2047,16384,12},100);})
                == Start::Reservation);
        std::cout << "PASS long-form opt-in, bounds, deadline grace, KV scaling and overflow\n";
    }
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
    {
        HostUse u;
        u.host = roomy(100);
        u.rss = 10 * mb;
        const Footprint f{mb, 128 * mb, 2048, 12};
        Ledger constrained;
        auto small = options("granite", {"--ram-mib=97", "--context=1792"});
        constrained.choose(small, u, f, 100);
        require(constrained.context == 512 && constrained.cost.kv == 32 * mb && constrained.reduced);
        auto soft = options("granite", {"--rss-mib=100", "--tokens=200"});
        Ledger active;
        active.choose(soft, u, f, 100);
        require(active.warning && active.context == 1024 && active.tokens == 64 && active.tokenLimit(1) == 1);
        u.rss = 100 * mb;
        require(!active.update(soft, u, 100));
        u.rss = 100 * mb + 1;
        require(active.update(soft, u, 100) && active.limit == Limit::Rss);
        u.rss = mb;
        require(active.update(soft, u, 100));
        Ledger fresh;
        require(!fresh.update(soft, u, 100));
        u.rss.reset();
        require(fresh.update(soft, u, 100) && fresh.limit == Limit::Unknown);
        u.rss = mb;
        Ledger cg, commit;
        u.cgroupHigh = 2 * mb;
        u.cgroupCurrent = 2 * mb;
        require(cg.update(soft, u, 100) && cg.limit == Limit::Cgroup);
        u.cgroupHigh.reset();
        u.commitFree = mb;
        require(commit.update(soft, u, 100) && commit.limit == Limit::Commit);
        u.commitFree.reset();
        Ledger unavailable;
        require(unavailable.update(soft, u, 2101) && unavailable.limit == Limit::Unknown);
        Ledger r;
        r.choose(small, u, f, 100);
        Buffers b;
        b.breakdown = true;
        b.context_tokens = r.context;
        b.batch_tokens = 512;
        b.model = mb;
        b.tensor_bytes = mb;
        b.context = 32 * mb;
        b.compute = 64 * mb;
        require(!r.account(small, b));
        b.compute++;
        require(r.account(small, b) && r.limit == Limit::Buffers);
        auto request = options("qwen4", {"--gpu-layers=12", "--vram-mib=193"});
        auto policy = options("qwen4", request.arguments(false));
        require(policy.vramMiB == 193 && policy.gpuLayers == 12);
        Ledger good;
        good.choose(policy, u, f, 100);
        // 25% of 4 GiB reserved, plus 193 MiB for weights/cache/scratch.
        require(good.deviceRoom(policy, 1217 * mb, 4096 * mb, true));
        require(good.deviceEstimate == 193 * mb);
        Ledger denied = good;
        require(!denied.deviceRoom(policy, 1217 * mb - 1, 4096 * mb, true));
        denied = good;
        require(!denied.deviceRoom(policy, 1, 0, true));
        denied = good;
        require(!denied.deviceRoom(policy, 5000 * mb, 4096 * mb, true));
        denied = good;
        require(!denied.deviceRoom(policy, 1024 * mb, 4096 * mb, false));
        b.context_tokens = 2048;
        b.device = true;
        b.free_vram = 1500 * mb;
        b.total_vram = 4096 * mb;
        b.device_total = 193 * mb;
        denied = good;
        require(denied.account(policy, b) && denied.limit == Limit::Device);
        b.device_model = mb;
        require(!good.account(policy, b));
        b.device_total++;
        require(good.account(policy, b) && good.limit == Limit::Device);
        for (const auto &arg : {"--context=0", "--context=513", "--context=2304", "--rss-mib=0",
                                "--vram-mib=1", "--rss-mib=4294967296"})
            require(attempt([&] { options("granite", {arg}); }) != Start::Ready);
        std::cout << "PASS resource boundaries, dynamic context, RSS, sticky pressure, stale samples, "
                     "synthetic platform and GPU admission, no device fallback\n";
    }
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

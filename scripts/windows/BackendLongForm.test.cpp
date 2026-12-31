#include <engine/llama/Llama_Engine.h>
#include <engine/llama/QuickChatBudget.h>
#include <iostream>
#include <stdexcept>

using namespace nanshe::core;
using namespace nanshe::engine::llama;
using namespace nanshe::engine::llama::detail;

#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (false)

static PlannerPolicy extended() {
    PlannerPolicy p;
    p.context_ceiling = 16384;
    p.max_total_tokens = 8192;
    p.max_continuations = 15;
    p.hard_deadline_ms = 3000000;
    return p;
}

// Deterministic slow output through the actual shared continuation loop.
struct Paced : ITokenBackend, IMonoClock {
    std::uint64_t ms = 1000;
    std::int32_t next = 0;
    std::uint64_t now_ms() const override { return ms; }
    bool sample(std::int32_t& t) override {
        ms += 120;
        t = next++;
        return true;
    }
    bool end_of_generation(std::int32_t t) const override { return t == 900; }
    bool decode(std::int32_t, std::uint32_t) override { return true; }
    bool piece(std::int32_t t, std::string& out) override {
        out.assign(1, static_cast<char>('a' + t % 23));
        return true;
    }
};

static GenerationResult replay(const TurnPlan& p, BackendKind device) {
    Paced port;
    const auto limits = device == BackendKind::Cpu ? decode_limits(p, port.ms) : p.limits();
    GenerationTurn turn(port, port, p.input_tokens, p.context_tokens, limits);
    return run_generation_turn(turn, p.continuation(), p.intent, device);
}

static void budgets(BackendKind device) {
    PlanInput in;
    in.runtime_context = 2048;
    in.input_tokens = 689;
    in.now_ms = 1000;
    in.client_deadline_ms = 241000;
    in.resident_automatic = true;
    in.intent = TaskIntent::Explain;
    CHECK(plan_turn(in, {}).total_tokens == 768);
    auto p = stage_plan(in, {}, device, true);
    CHECK(p.total_tokens == 1343 && p.max_continuations == 2);
    CHECK(long_form_plan(in, {}, device, 768).total_tokens == 768);
    CHECK(long_form_plan(in, {}, device, 769).total_tokens == 769);
    CHECK(long_form_plan(in, {}, device, 8192).total_tokens == 1343);
    CHECK(!long_form_plan(in, {}, device, 8193).admitted);
    in.intent = TaskIntent::QuickChat;
    CHECK(plan_turn(in, {}).deadline_ms == 61000);
    p = stage_plan(in, {}, device, true);
    CHECK(p.total_tokens == 1024 && p.deadline_ms > 120000 && p.deadline_ms <= 241000);
    CHECK(decode_limits(p, 5000).deadline_ms > 65000);
    const auto old = replay(plan_turn(in, {}), device);
    CHECK(old.stop == StopReason::Deadline && old.counters.accepted == 500);
    const auto scaled = replay(p, device);
    CHECK(scaled.stop == StopReason::ModelEog && scaled.counters.accepted == 900);
    CHECK(scaled.timings.decode_ms == 108120 && scaled.counters.slices == 3);
    in.client_deadline_ms = 61000;
    CHECK(replay(stage_plan(in, {}, device, true), device).stop == StopReason::Deadline);
    CHECK(stage_plan(in, {}, device, true).deadline_ms == 61000);
    in.input_tokens = 2032;
    CHECK(!stage_plan(in, {}, device, true).admitted);
    in.input_tokens = UINT32_MAX;
    CHECK(!stage_plan(in, {}, device, true).admitted);
    in.input_tokens = 8176;
    in.runtime_context = 16384;
    in.client_deadline_ms = UINT64_MAX;
    auto policy = extended();
    auto plan = [&] { return long_form_plan(in, policy, device, 8192); };
    CHECK(!plan().admitted);
    in.supported_context = 16384;
    CHECK(plan().total_tokens == 8192 && plan().deadline_ms > 1400000);
    CHECK(long_form_plan(in, policy, device, 0).total_tokens == 8192);
    ++in.input_tokens;
    CHECK(plan().total_tokens == 8191);
    in.supported_context = 12288;
    CHECK(plan().total_tokens == 4095);
    in.resource_token_ceiling = 64;
    in.client_max_body_bytes = 200;
    policy.hard_deadline_ms = 100;
    CHECK(plan().total_tokens == 64 && plan().max_body_bytes == 200 && plan().deadline_ms == 1100);
    in.now_ms = UINT64_MAX - 10;
    CHECK(plan().deadline_ms == UINT64_MAX);
    CHECK(!valid_window(16385, 32768) && !valid_window(4097, 8192));
    CHECK(!valid_window(8192, 4096) && valid_window(16384, 16384));
}

struct Window : LoadObserver {
    std::uint32_t context_tokens() const noexcept override { return 16384; }
    bool proceed(LoadPoint, std::uint64_t, std::uint64_t) noexcept override { return true; }
};

// Synthetic Granite cycle with training context 16384, then stock EOG fixture.
int main(int argc, char** argv) {
    for (auto device : {BackendKind::Cpu, BackendKind::Unverified, BackendKind::VerifiedCuda})
        budgets(device);
    CHECK(argc == 3);
    Window window;
    Llama_Engine model;
    CHECK(model.set_thread_count(1));
    CHECK(!model.load_supervised(argv[2], &window));
    CHECK(model.load_supervised(argv[1], &window));
    TypedTurnRequest req;
    std::atomic<bool> cancel{false};
    bool withdrawn = false, expired = false;
    std::function<bool()> pressure = [&] { return withdrawn; };
    req.cancel = &cancel;
    req.pressure = &pressure;
    req.planner = [&](std::uint32_t count, std::uint32_t runtime, std::uint32_t training) {
        PlanInput in;
        in.input_tokens = count;
        in.runtime_context = runtime;
        in.supported_context = training;
        in.now_ms = SteadyMonoClock{}.now_ms();
        in.client_deadline_ms = expired ? 1 : after_ms(in.now_ms, 120000);
        return long_form_plan(in, extended(), model.backend_kind(), 8192);
    };
    auto run = [&] { return model.generate_formatted("Start", false, req).result; };
    unsigned previews = 0;
    std::function<void(std::string_view)> preview = [&](std::string_view) { ++previews; };
    req.preview = &preview;
    auto out = run();
    std::cout << "accepted=" << out.counters.accepted << " slices=" << out.counters.slices
              << " stop=" << stop_reason_name(out.stop) << " previews=" << previews << std::endl;
    CHECK(out.stop == StopReason::TotalTokens && out.counters.accepted == 8192);
    CHECK(out.counters.slices == 16 && !out.body.empty() && previews > 1);
    const auto previous = previews;
    cancel = true;
    CHECK(run().stop == StopReason::Cancelled);
    cancel = false;
    withdrawn = true;
    CHECK(run().stop == StopReason::ResourcePressure);
    withdrawn = false;
    expired = true;
    out = run();
    CHECK(out.stop == StopReason::Deadline && out.body.empty() && previews == previous);
    expired = false;
    model.unload_model_asset();
    CHECK(model.load_model_asset(argv[2]));
    out = run();
    CHECK(out.stop == StopReason::ModelEog && out.body == "Hello synthetic");
    std::cout << "PASS budgets, CPU long generation, cancellation, pressure, deadline and fresh EOG\n";
}

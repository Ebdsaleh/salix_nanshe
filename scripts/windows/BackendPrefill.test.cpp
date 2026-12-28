// Standalone against the normal CPU engine and make_synthetic_granite_gguf.py (default).
#include <engine/llama/GraniteConversationEngine.h>
#include <algorithm>
#include <atomic>
#include <functional>
#include <iostream>
#include <stdexcept>

using namespace nanshe::core;
using namespace nanshe::engine::llama;

static void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

int main(int argc, char** argv) try {
    GraniteConversationEngine model;
    check(argc == 2 && model.set_thread_count(1) && model.load_model_asset(argv[1]), "load");
    const auto original = model.residency();
    TypedTurnOptions opts;
    opts.adaptive = true;
    opts.intent = TaskIntent::Explain;
    std::function<bool()> probe = [] { return true; };
    opts.pressure = &probe;
    std::string input = "test";
    auto stage = [&] { return model.generate_stage("test", input, opts); };
    const auto refused = stage();
    check(refused.stop == StopReason::ResourcePressure && !refused.counters.evaluated_input &&
          !refused.counters.sampled && refused.body.empty(), "initial withdrawal");
    check(refused.counters.prompt_tokens < 550, "template");
    for (auto i = refused.counters.prompt_tokens; i < 550; ++i) input += " one";

    // Model a 30s non-revivable lease at 130 ms/token. Progress comes from
    // actual llama KV positions. Neither wall time nor a test-only engine is used.
    unsigned last = 0, largest = 0;
    probe = [&] {
        const unsigned pos = model.usage().kv_positions;
        check(pos >= last, "KV rollback");
        largest = std::max(largest, pos - last);
        last = pos;
        return largest * 130 >= 30000;
    };
    const auto r = stage();
    std::cout << r.plan << " evaluated=" << r.counters.evaluated_input
              << " max_gap=" << largest << " sampled=" << r.counters.sampled
              << " accepted=" << r.counters.accepted << " stop=" << unsigned(r.stop)
              << " prefill_ms=" << r.timings.prefill_ms << " decode_ms=" << r.timings.decode_ms << std::endl;
    check(r.counters.prompt_tokens == 550, "prompt shape");
    check(r.outcome == TurnOutcome::Completed && r.stop == StopReason::ModelEog &&
          r.counters.evaluated_input == 550 && largest <= 64 && r.counters.accepted &&
          r.body == "Hello synthetic", "lease gap");
    probe = [&] { return model.usage().kv_positions >= 100; };
    const auto partial = stage();
    check(partial.stop == StopReason::ResourcePressure && partial.outcome == TurnOutcome::Failed &&
          partial.counters.evaluated_input >= 100 && partial.counters.evaluated_input < 550 &&
          !partial.counters.uncertain_batch && !partial.counters.sampled && partial.body.empty(), "partial prefill");
    opts.client_deadline_ms = 1;
    check(stage().stop == StopReason::Deadline, "deadline");
    opts.client_deadline_ms = 0;
    std::atomic<bool> cancel{false};
    opts.cancel = &cancel;
    probe = [&] { if (model.usage().kv_positions) cancel.store(true); return false; };
    const auto stopped = stage();
    check(stopped.stop == StopReason::Cancelled && stopped.counters.evaluated_input &&
          !stopped.counters.sampled && stopped.body.empty(), "cancel");
    cancel.store(false);
    probe = [] { return false; };
    const auto a = model.generate_turn("Remember my number is seven.", opts);
    const auto b = model.generate_turn("What is my number?", opts);
    const auto after = model.residency();
    check(a.history_committed && b.history_committed && a.body == r.body && b.body == r.body &&
          b.counters.prompt_tokens > a.counters.prompt_tokens && original.model == after.model &&
          after.load_serial == 1 && !after.unload_count, "context reuse");
    std::cout << "PASS withdrawal, deadline, cancellation, contextual prompts "
              << a.counters.prompt_tokens << "/" << b.counters.prompt_tokens << " load=1 unload=0\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}

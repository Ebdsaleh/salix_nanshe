// Standalone CPU stage regression. Default synthetic Granite GGUF only.
// Optional --paced charges real elapsed time at the observed ERIDU prompt rate.
#include <engine/llama/GraniteConversationEngine.h>
#include <chrono>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace nanshe::core;
using namespace nanshe::engine::llama;

static void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

int main(int argc, char** argv) try {
    const bool paced = argc == 3 && std::string(argv[2]) == "--paced";
    GraniteConversationEngine model;
    check((argc == 2 || paced) && model.set_thread_count(1) && model.load_model_asset(argv[1]), "load");
    const auto before = model.residency();
    TypedTurnOptions opts;
    opts.adaptive = true;
    opts.intent = classify_intent("Hello");
    check(opts.intent == TaskIntent::QuickChat, "classification");
    std::function<bool()> probe = [] { return true; };
    opts.pressure = &probe;
    std::string input = "Current user: Hello";
    auto stage = [&] { return model.generate_stage("test", input, opts); };
    const auto base = stage();
    check(base.stop == StopReason::ResourcePressure && base.counters.prompt_tokens < 541, "withdrawal");
    for (auto i = base.counters.prompt_tokens; i < 541; ++i) input = " one" + input;
    const SteadyMonoClock clock;
    const auto start = clock.now_ms();
    unsigned last = 0, slices = 0;
    probe = [&] {
        const auto pos = model.usage().kv_positions;
        if (pos > last && pos <= 541) {
            check(pos - last <= 64, "poll gap");
            if (paced) std::this_thread::sleep_for(std::chrono::milliseconds((pos - last) * 142));
            ++slices;
            last = pos;
        }
        return false;
    };
    opts.client_deadline_ms = start + 240000;
    const auto a = stage();
    std::cout << a.plan << " evaluated=" << a.counters.evaluated_input << " sampled=" << a.counters.sampled
              << " accepted=" << a.counters.accepted << " stop=" << unsigned(a.stop)
              << " slices=" << slices << " prefill_ms=" << a.timings.prefill_ms
              << " first_from_decode_ms=" << a.timings.first_token_ms << " total_ms=" << a.timings.total_ms << std::endl;
    check(a.counters.prompt_tokens == 541 && a.counters.evaluated_input == 541 && slices >= 9 &&
          a.stop == StopReason::ModelEog && a.body == "Hello synthetic" && a.counters.accepted == 2, "completion");
    check(!paced || a.timings.prefill_ms > 60000, "paced prefill");
    probe = [] { return false; };
    input = "Prior user: Hello\nPrior assistant: " + a.body + "\nCurrent user: Repeat that";
    const auto b = stage();
    const auto after = model.residency();
    check(b.stop == StopReason::ModelEog && b.body == a.body && after.model == before.model &&
          after.load_serial == 1 && !after.unload_count, "contextual second stage");
    opts.client_deadline_ms = clock.now_ms() + 20;
    probe = [] { std::this_thread::sleep_for(std::chrono::milliseconds(25)); return false; };
    check(stage().stop == StopReason::Deadline, "client deadline");
    std::cout << "PASS two stages load=1 unload=0 and short client deadline\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}

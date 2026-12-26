// NANSHE-INTERRUPTIBLE-INFERENCE-M01 on the REAL llama.cpp runtime with SYNTHETIC weights (a
// generated never-EOG Granite-format GGUF, not a real model; no answer quality is measured).
//   1. A request cancelled mid-decode through the worker is Cancelled with its exact prefix,
//      records no history, and the SAME loaded model (same handle, load serial 1, no unload)
//      then serves the next request.
//   2. A cancel already set before prefill stops before any prompt batch (sampled 0).
//   3. A cancel raised while a multi-batch prompt is being prefilled ends Cancelled, never as
//      a decode failure (llama.cpp abort callback + batch checkpoints).
// Follow-up turns use small token ceilings: the generated model decodes at about 3.5 tokens/s on
// two cores, and only their outcome, prompt size and residency matter here.
// Usage: nanshe_synthetic_cancellation_test MODEL.gguf
#include <core/InferenceWorker.h>
#include <core/StagePrompt.h>
#include <engine/llama/GraniteConversationEngine.h>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

using namespace nanshe::core;
using nanshe::engine::llama::ConversationModelProfile;
using nanshe::engine::llama::GraniteConversationEngine;
using W = InferenceWorker;

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    std::cout << (ok ? "PASS " : "FAIL ") << what << "\n";
    if (!ok) ++failures;
}
std::string residency(const ModelResidency& r) {
    return "reported=" + std::to_string(r.reported) + " loaded=" + std::to_string(r.loaded) +
           " load_serial=" + std::to_string(r.load_serial) + " unload_count=" + std::to_string(r.unload_count);
}
// Resource pressure after `n` token boundaries: a deterministic early end (Partial) that keeps
// follow-up turns short. The conversation path has no generated-token ceiling of its own
// (TypedTurnOptions::max_total_tokens is a stage ceiling), so pressure is the bounded hook.
struct ShortTurn {
    std::atomic<int> calls{0};
    int n;
    std::function<bool()> hook;
    explicit ShortTurn(int limit) : n(limit), hook([this] { return ++calls > n; }) {}
};

std::uint32_t quick_prompt_tokens(W& w, const std::string& text) {
    ShortTurn brief(2);   // only the prompt size matters
    W::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::QuickChat; o.pressure = &brief.hook;
    const auto r = w.submit(text, o).result.get();
    return r.has_typed ? r.typed.counters.prompt_tokens : 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) { std::cerr << "usage: MODEL.gguf\n"; return 2; }
    const std::string model = argv[1];
    std::cout << "SYNTHETIC weights: real llama.cpp runtime, generated Granite-format GGUF, not a real model\n";

    // --- 1. through the worker ---------------------------------------------------------------
    auto e1 = std::make_unique<GraniteConversationEngine>(ConversationModelProfile::Granite33);
    if (!e1->load_model_asset(model)) { std::cerr << "load failed\n"; return 2; }
    W w(std::move(e1), 4, 1024);
    const ModelResidency before = w.model_residency();
    check(before.reported && before.loaded && before.model && before.load_serial == 1 && before.unload_count == 0,
          "model resident before: " + residency(before));

    W::Ticket a;
    std::promise<void> published;
    auto bound = published.get_future();
    std::atomic<int> seen{-1};
    // This cycle fixture emits one complete ASCII word per token. Pressure
    // also runs around prefill batches and cannot count generated output.
    unsigned emitted = 0;
    std::string prefix;
    std::function<void(std::string_view)> preview = [&](std::string_view body) {
        if (++emitted == 21) {
            prefix.assign(body);
            bound.wait();  // publish the ticket before cancellation, even on a fast worker
            seen = static_cast<int>(w.cancel(a));
        }
    };
    W::SubmitOptions code; code.adaptive = true; code.intent = TaskIntent::Code; code.preview = &preview;
    a = w.submit("Write a C++ program that counts from one to seven forever.", code);
    published.set_value();
    const auto ra = a.result.get();
    check(seen.load() == static_cast<int>(W::CancelResult::CancelRequested), "cancel accepted from the worker callback");
    check(ra.code == W::ResultCode::Cancelled && ra.has_typed && ra.typed.outcome == TurnOutcome::Cancelled &&
              ra.typed.stop == StopReason::Cancelled,
          "mid-decode request Cancelled: " + describe_result(ra.typed));
    check(emitted == 21 && ra.typed.counters.accepted == 21 && ra.typed.body == prefix &&
              !ra.typed.body.empty() && ra.typed.counters.body_bytes == ra.typed.body.size(),
          "exact partial output retained (21 tokens, " + std::to_string(ra.typed.body.size()) + " bytes)");
    const auto sa = w.status(a);
    check(sa.phase == W::RequestPhase::Finished && sa.cancel_requested && sa.outcome == W::FinalOutcome::Cancelled,
          "status Finished/Cancelled with cancel_requested");
    const ModelResidency mid = w.model_residency();
    check(mid.model == before.model && mid.load_serial == 1 && mid.unload_count == 0 && mid.loaded,
          "same model handle, not unloaded or reloaded: " + residency(mid));

    // History: the cancelled turn must not have been recorded. Compare the prompt of the same
    // QuickChat text on this worker with a fresh engine that has no history.
    const std::uint32_t after_cancel = quick_prompt_tokens(w, "Hello there.");
    auto e2 = std::make_unique<GraniteConversationEngine>(ConversationModelProfile::Granite33);
    GraniteConversationEngine* direct = e2.get();
    if (!e2->load_model_asset(model)) { std::cerr << "second load failed\n"; return 2; }
    W fresh(std::move(e2), 2, 1024);
    const std::uint32_t no_history = quick_prompt_tokens(fresh, "Hello there.");
    check(after_cancel != 0 && after_cancel == no_history,
          "cancelled turn left no history (prompt tokens " + std::to_string(after_cancel) + " == " + std::to_string(no_history) + ")");
    ShortTurn eight(8);
    W::SubmitOptions quick; quick.adaptive = true; quick.intent = TaskIntent::QuickChat; quick.pressure = &eight.hook;
    const auto rb = w.submit("Say hello again.", quick).result.get();
    check(rb.code == W::ResultCode::Completed && rb.has_typed &&
              (rb.typed.outcome == TurnOutcome::Completed || rb.typed.outcome == TurnOutcome::Partial) && rb.typed.counters.accepted > 0,
          "the same resident model serves the next request: " + describe_result(rb.typed));
    const ModelResidency after = w.model_residency();
    check(after.model == before.model && after.load_serial == 1 && after.unload_count == 0, "residency unchanged after reuse: " + residency(after));
    fresh.stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);   // `direct` is no longer owned below
    (void)direct;
    w.stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);

    // --- 2 and 3. engine directly (prefill checkpoints) --------------------------------------
    GraniteConversationEngine engine(ConversationModelProfile::Granite33);
    if (!engine.load_model_asset(model)) { std::cerr << "third load failed\n"; return 2; }
    const ModelResidency r0 = engine.residency();
    std::atomic<bool> preset{true};
    TypedTurnOptions o; o.adaptive = true; o.intent = TaskIntent::Explain; o.cancel = &preset;
    const auto pre = engine.generate_turn("Explain the seven-word cycle.", o);
    check(pre.outcome == TurnOutcome::Cancelled && pre.stop == StopReason::Cancelled && pre.counters.sampled == 0 && pre.body.empty(),
          "cancel set before prefill: Cancelled, nothing sampled: " + describe_result(pre));

    std::string user;
    while (user.size() + 40 < kMaxStageUserBytes) user += "one two three four five six seven. ";
    std::atomic<bool> late{false};
    std::thread raiser([&] { std::this_thread::sleep_for(std::chrono::milliseconds(2)); late.store(true); });
    TypedTurnOptions so; so.adaptive = true; so.intent = TaskIntent::Explain; so.cancel = &late; so.max_total_tokens = 8;
    const auto during = engine.generate_stage("Summarise the text.", user, so);
    raiser.join();
    check(during.outcome == TurnOutcome::Cancelled && during.stop == StopReason::Cancelled && during.failure == InferenceFailureCode::None,
          "cancel during a " + std::to_string(during.counters.prompt_tokens) + "-token prefill ends Cancelled, not Failed (sampled=" +
              std::to_string(during.counters.sampled) + (during.counters.sampled == 0 ? ", stopped inside prefill)" : ", prefill had finished)"));

    std::atomic<bool> none{false};
    ShortTurn brief(8);
    TypedTurnOptions ok; ok.adaptive = true; ok.intent = TaskIntent::QuickChat; ok.cancel = &none; ok.pressure = &brief.hook;
    const auto next = engine.generate_turn("Hello.", ok);
    check((next.outcome == TurnOutcome::Completed || next.outcome == TurnOutcome::Partial) && next.counters.accepted > 0,
          "after aborted prefill the model serves normally: " + describe_result(next));
    const ModelResidency r1 = engine.residency();
    check(r1.model == r0.model && r1.load_serial == r0.load_serial && r1.unload_count == r0.unload_count && r1.loaded,
          "engine residency unchanged across prefill cancellations");

    std::cout << (failures ? "RED" : "GREEN") << ": synthetic-weights cancellation, " << failures << " failure(s)\n";
    return failures ? 1 : 0;
}

// Standalone integration check. "fixture" uses make_synthetic_granite_gguf.py.
// "qwen" requires a trusted trained local model and never substitutes a fixture.
#include <engine/llama/GraniteConversationEngine.h>
#include <engine/llama/LlamaDevicePolicy.h>
#include <iostream>
#include <stdexcept>

using namespace nanshe::engine::llama;
using namespace nanshe::core;

static void check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct Admission final : LoadObserver {
    bool veto = false;
    bool device = false;
    bool proceed(LoadPoint point, std::uint64_t free, std::uint64_t total) noexcept override {
        if (point == LoadPoint::Device) device = free && free <= total;
        return !(veto && point == LoadPoint::Context);
    }
};

static void placement_checks() {
    detail::CudaWork trace;
    trace.blocks = 40;
    trace.expected = 3;
    trace.mark("output.weight");
    trace.mark("blk.39.attn_q.weight");
    trace.mark("blk.39.ffn_down.weight");
    trace.mark("blk.37.attn_q.weight");
    trace.mark("blk.-1.attn_q.weight");
    trace.mark("blk.9999999999999.foo");
    check(!trace.finish(true, true) && trace.rejected, "missing layer accepted");
    trace.rejected = false;
    trace.begin();
    trace.mark("token_embd.weight");
    trace.mark("blk.38.ffn_down.weight");
    trace.mark("blk.39.ffn_down.weight");
    check(trace.finish(true, true) && trace.prefill_layers == 3, "tied output");
    trace.begin();
    check(!trace.finish(false, true) && trace.rejected, "stale prefill credited");
    trace.begin();
    check(!trace.local(nullptr), "null buffer");
}

static void fixture_checks(const char* path) {
    Llama_Engine raw;
    check(!raw.set_gpu_offload_policy({129, false}) && !raw.set_gpu_offload_policy({-1, false}),
          "invalid layers");
    Admission allocation;
    allocation.veto = true;
    check(!raw.load_supervised(path, &allocation) && !raw.residency().loaded &&
          !raw.residency().load_serial && !raw.usage().tensor_bytes, "allocation veto leaked");
    check(raw.residency().unload_count == 1, "unpublished weights not released");
    if (!Llama_Engine::probe_cuda().device) {
        check(raw.set_gpu_offload_policy({1, false}) && !raw.load_model_asset(path), "silent fallback");
        check(raw.set_gpu_offload_policy({1, true}) && !raw.load_supervised(path, &allocation),
              "supervised fallback");
        check(raw.load_model_asset(path) && raw.backend_kind() == BackendKind::Cpu &&
              raw.backend_diagnostics().find("cpu_fallback_used=yes") != std::string::npos, "explicit fallback");
        raw.unload_model_asset();
        check(!raw.residency().loaded && raw.residency().unload_count == 2, "unload accounting");
    }
}

int main(int argc, char** argv) try {
    check(argc == 4, "usage: backend_cuda_probe fixture|qwen MODEL LAYERS");
    const bool fixture = std::string(argv[1]) == "fixture";
    int layers = -1;
    check((fixture || std::string(argv[1]) == "qwen") && parse_gpu_layers(argv[3], layers), "invalid selection");
    placement_checks();
    if (fixture) fixture_checks(argv[2]);
    GraniteConversationEngine engine(fixture ? ConversationModelProfile::Granite33 :
                                     ConversationModelProfile::Qwen4, {layers, false});
    Admission admission;
    const bool loaded = engine.load_supervised(argv[2], admission);
    std::cout << engine.backend_diagnostics() << std::endl;
    check(loaded && admission.device == (layers > 0), "strict load");
    const auto initial = engine.residency();
    const auto usage = engine.usage();
    check(initial.loaded && initial.load_serial == 1 && usage.device == (layers > 0), "residency");
    if (layers) check(usage.device_model && usage.device_total >= usage.device_model, "placement");
    TypedTurnOptions opts;
    opts.adaptive = true;
    std::atomic<bool> cancel{false};
    opts.cancel = &cancel;
    std::string preview;
    std::function<void(std::string_view)> stream = [&](auto text) { preview.assign(text); };
    opts.preview = &stream;
    std::function<bool()> pressure = [] { return false; };
    opts.pressure = &pressure;
    if (fixture) {
        auto stage = [&] { return engine.generate_stage("test", "hello", opts); };
        pressure = [] { return true; };
        check(stage().stop == StopReason::ResourcePressure, "pressure");
        pressure = [] { return false; };
        opts.client_deadline_ms = 1;
        check(stage().stop == StopReason::Deadline, "deadline");
        opts.client_deadline_ms = 0;
        cancel = true;
        check(stage().stop == StopReason::Cancelled, "prefill cancel");
        cancel = false;
        unsigned checks = 0;
        pressure = [&] { if (++checks == 2) cancel.store(true); return false; };
        std::string long_prompt;
        for (int i = 0; i < 140; ++i) long_prompt += " one";
        const auto stopped = engine.generate_stage("test", long_prompt, opts);
        check(stopped.stop == StopReason::Cancelled && stopped.counters.evaluated_input > 0 &&
              stopped.counters.evaluated_input < stopped.counters.prompt_tokens &&
              !stopped.counters.sampled, "mid-prefill cancellation");
        pressure = [] { return false; };
        cancel = false;
        stream = [&](auto) { cancel = true; };
        check(stage().stop == StopReason::Cancelled, "decode cancel");
        cancel = false;
        stream = [&](auto text) { preview.assign(text); };
        opts.max_total_tokens = 1;
        const auto partial = stage();
        check(partial.stop == StopReason::TotalTokens && partial.outcome == TurnOutcome::Partial &&
              !partial.body.empty(), "partial");
        opts.max_total_tokens = 0;
    }
    for (const char* prompt : {"Remember my marker is amber. Acknowledge in one sentence.",
                               "What marker did I give you? Answer in one sentence."}) {
        preview.clear();
        const auto r = engine.generate_turn(prompt, opts);
        std::cout << describe_result(r) << "\n" << engine.backend_diagnostics() << std::endl;
        check(r.outcome == TurnOutcome::Completed && r.stop == StopReason::ModelEog &&
              r.history_committed && !r.body.empty() && preview == r.body &&
              r.counters.evaluated_input == r.counters.prompt_tokens && r.counters.accepted,
              "incomplete or unstreamed reply");
        check(r.backend == (layers ? BackendKind::VerifiedCuda : BackendKind::Cpu), "execution");
        if (layers) check(engine.backend_diagnostics().find("cuda_decode_layers=0 ") == std::string::npos,
                          "no GPU token decode");
        if (fixture) check(r.body == "Hello synthetic", "fixture bytes");
        const auto now = engine.residency();
        check(initial.model == now.model && now.load_serial == 1 && !now.unload_count, "reload");
    }
    engine.unload_model_asset();
    check(!engine.residency().loaded && engine.residency().unload_count == 1, "release");
    std::cout << "PASS two completed turns, mode=" << argv[1] << " requested_layers=" << layers << "\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

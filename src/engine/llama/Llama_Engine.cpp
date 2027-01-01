// Shared llama.cpp facade for bounded CPU and CUDA inference.
#include <engine/llama/Llama_Engine.h>
#include <engine/llama/Granite33TextChat.h>
#include <core/GenerationTurn.h>
#include <optional>
#include <llama.h>
#ifdef NANSHE_PACKET_MEMORY
#include <llama-ext.h>
#elif defined(NANSHE_WITH_CUDA) && NANSHE_WITH_CUDA
#include "../../../vendor/llama-cpp/src/llama-ext.h"
#endif
#include <ggml-backend.h>
// OpenBSD's pre-existing nanshe-d directly compiles this translation unit.
#ifndef NANSHE_WITH_CUDA
#define NANSHE_WITH_CUDA 0
#endif

#include "LlamaDecodePort.h"
#include "QuickChatBudget.h"
#include "LlamaDevicePolicy.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iomanip>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace nanshe::engine::llama {
namespace {

constexpr std::size_t MaxInputBytes = 1024;
constexpr int32_t ContextTokens = 2048;
constexpr int32_t BatchTokens = 512;
constexpr int32_t MaxGeneratedTokens = 128;   // legacy per-request budget (core::legacy_plan)
static_assert(MaxGeneratedTokens == 128, "legacy_plan hard-codes the historical 128-token budget");
constexpr std::size_t MaxOutputBytes = 65536;

EngineTurn refused_turn(const char* legacy, nanshe::core::InferenceFailureCode failure,
                        nanshe::core::DiagnosticCode diagnostic, nanshe::core::TaskIntent intent,
                        nanshe::core::BackendKind backend) {
    EngineTurn t;
    t.result.outcome = nanshe::core::TurnOutcome::Refused;
    t.result.stop = nanshe::core::StopReason::AdmissionRefused;
    t.result.check = nanshe::core::StructureCheck::NotRun;
    t.result.failure = failure;
    t.result.diagnostic = diagnostic;
    t.result.intent = intent;
    t.result.backend = backend;
    t.legacy_error = legacy;
    return t;
}
std::string legacy_text(const EngineTurn& t) {
    return t.legacy_error.empty() ? t.result.body : t.legacy_error;
}

} // namespace

struct Llama_Engine::Pimpl {
    llama_model* model = nullptr;
    llama_context* context = nullptr;
    ggml_backend_dev_t selected[2]{};
    detail::CudaWork work{};
    std::string pci = "none";
    std::string gpu_failure = "none";
    const llama_vocab* vocab = nullptr;
    GpuOffloadPolicy gpu_policy{};
    bool cpu_fallback_used = false;
    bool cuda_compiled = NANSHE_WITH_CUDA != 0;
    bool gpu_runtime_available = false;
    std::string gpu_device_name = "none";
    std::size_t gpu_free_bytes = 0;
    std::size_t gpu_total_bytes = 0;
    std::size_t gpu_free_after_load_bytes = 0;
    int generated_tokens = 0;
    double generation_seconds = 0.0;
    int configured_layers = 0;
    int model_layers = 0;
    std::string load_status = "not_loaded";
    std::uint32_t threads = 4;
    nanshe::core::GenerationResult last_result{};
    bool has_last_result = false;
    // Residency identity (NANSHE-INTERRUPTIBLE-INFERENCE-M01); readable from any thread.
    std::atomic<std::uint64_t> load_serial{0};
    std::atomic<std::uint64_t> unload_count{0};
    std::atomic<const void*> resident{nullptr};
};

Llama_Engine::Llama_Engine() : pimpl(std::make_unique<Pimpl>()) {
    detail::ensure_backend();
}

Llama_Engine::~Llama_Engine() {
    unload_model_asset();
}

bool Llama_Engine::set_gpu_offload_policy(const GpuOffloadPolicy& selected) noexcept {
    if (!valid_gpu_policy(selected) || pimpl->model) return false;
    pimpl->gpu_policy = selected;
    return true;
}

std::string Llama_Engine::backend_diagnostics() const {
    std::ostringstream out;
    out << "cuda_compiled=" << (pimpl->cuda_compiled ? "yes" : "no")
        << " gpu_runtime_available=" << (pimpl->gpu_runtime_available ? "yes" : "no")
        << " gpu_device=" << pimpl->gpu_device_name
        << " requested_gpu_layers=" << pimpl->gpu_policy.layers
        << " configured_gpu_layers=" << pimpl->configured_layers
        << " model_layers=" << pimpl->model_layers
        << " cpu_fallback_used=" << (pimpl->cpu_fallback_used ? "yes" : "no")
        << " device_free_bytes=" << pimpl->gpu_free_bytes
        << " device_total_bytes=" << pimpl->gpu_total_bytes
        << " device_free_after_load_bytes=" << pimpl->gpu_free_after_load_bytes;
    if (pimpl->gpu_runtime_available && pimpl->gpu_free_after_load_bytes > 0 &&
        pimpl->gpu_free_after_load_bytes <= pimpl->gpu_free_bytes)
        out << " observed_device_free_delta_bytes="
            << (pimpl->gpu_free_bytes - pimpl->gpu_free_after_load_bytes);
    else
        out << " observed_device_free_delta_bytes=unavailable";
    const auto& work = pimpl->work;
    out << " cuda_pci=" << pimpl->pci
        << " cuda_failure=" << pimpl->gpu_failure
        << " load_serial=" << pimpl->load_serial.load()
        << " unload_count=" << pimpl->unload_count.load()
        << " resident=" << (pimpl->resident.load() ? "yes" : "no")
        << " cuda_prefill_layers=" << work.prefill_layers
        << " cuda_decode_layers=" << work.decode_layers
        << " cuda_placement_rejected=" << (work.rejected ? "yes" : "no");
    if (pimpl->context) {
        const auto u = usage();
        char arch[48]{};
        const auto length = llama_model_meta_val_str(pimpl->model, "general.architecture", arch, sizeof(arch));
        const std::string_view id = length > 0 && static_cast<std::size_t>(length) < sizeof(arch)
            ? std::string_view(arch, static_cast<std::size_t>(length)) : std::string_view{};
        const bool safe = !id.empty() && id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-")
            == std::string_view::npos;
        out << " model_arch=" << (safe ? id : std::string_view{"unknown"})
            << " model_parameters=" << llama_model_n_params(pimpl->model)
            << " model_tensor_bytes=" << u.tensor_bytes
            << " device_weight_bytes=" << u.device_model
            << " device_buffer_bytes=" << u.device_total
            << " device_free_now=" << u.free_vram;
    }
    out << " actual_gpu_layers=" << (work.prefill_layers && !work.rejected
            ? std::to_string(work.prefill_layers) : "UNVERIFIED")
        << " status=" << pimpl->load_status;
    return out.str();
}

std::string Llama_Engine::last_generation_metrics() const {
    std::ostringstream out;
    out << "generated_tokens=" << pimpl->generated_tokens
        << " decode_seconds=" << std::fixed << std::setprecision(3)
        << pimpl->generation_seconds;
    if (pimpl->generation_seconds > 0.0)
        out << " generated_tokens_per_second=" << std::setprecision(2)
            << (static_cast<double>(pimpl->generated_tokens) /
                pimpl->generation_seconds);
    else
        out << " generated_tokens_per_second=unavailable";
    if (pimpl->has_last_result) {
        const auto& r = pimpl->last_result;
        out << " prompt_tokens=" << r.counters.prompt_tokens
            << " evaluated_input=" << r.counters.evaluated_input
            << " sampled_tokens=" << r.counters.sampled
            << " accepted_tokens=" << r.counters.accepted
            << " prefill_ms=" << r.timings.prefill_ms
            << " first_token_from_decode_ms=" << r.timings.first_token_ms
            << " total_ms=" << r.timings.total_ms
            << " terminal_reason=" << static_cast<unsigned>(r.stop)
            << " cuda_prefill_layers=" << pimpl->work.prefill_layers
            << " cuda_decode_layers=" << pimpl->work.decode_layers;
    }
    return out.str();
}

bool Llama_Engine::load_model_asset(const std::string& asset_path) {
    return load_supervised(asset_path, nullptr);
}

ModelUsage Llama_Engine::probe_cuda() {
    ModelUsage use;
    detail::ensure_backend();
    const auto probe = detail::observe_device(detail::selected_cuda());
    use.device = probe.device != nullptr;
    use.free_vram = probe.free_bytes;
    use.total_vram = probe.total_bytes;
    return use;
}

ModelUsage Llama_Engine::usage() const {
    ModelUsage use;
    if (!pimpl->context || !pimpl->model) return use;
    use.tensor_bytes = llama_model_size(pimpl->model);
    use.context_tokens = llama_n_ctx(pimpl->context);
    use.batch_tokens = llama_n_batch(pimpl->context);
    if (auto mem = llama_get_memory(pimpl->context)) {
        const auto last = llama_memory_seq_pos_max(mem, 0);
        if (last >= 0) use.kv_positions = static_cast<std::uint32_t>(last) + 1u;
    }
    const auto probe = detail::observe_device(pimpl->selected[0]);
    use.device = probe.device != nullptr;
    use.free_vram = probe.free_bytes;
    use.total_vram = probe.total_bytes;
#if defined(NANSHE_PACKET_MEMORY) || NANSHE_WITH_CUDA
    // Pinned vendor extension. Report the allocated buffers separately from
    // logical tensor size and occupied sequence positions.
    for (const auto& entry : llama_get_memory_breakdown(pimpl->context)) {
        const auto& mb = entry.second;
        use.model += mb.model;
        use.context += mb.context;
        use.compute += mb.compute;
        if (probe.device && ggml_backend_buft_get_device(entry.first) == probe.device &&
            !ggml_backend_buft_is_host(entry.first)) {
            use.device_model += mb.model;
            use.device_total += mb.total();
        }
        use.breakdown = true;
    }
#endif
    return use;
}

bool Llama_Engine::load_supervised(const std::string& asset_path, LoadObserver* observer) {
    unload_model_asset();
    pimpl->load_status = "invalid_model_path";
    pimpl->gpu_failure = "none";
    pimpl->pci = "none";
    pimpl->cpu_fallback_used = false;
    pimpl->configured_layers = 0;
    pimpl->model_layers = 0;
    pimpl->gpu_runtime_available = false;
    pimpl->gpu_device_name = "none";
    pimpl->gpu_free_bytes = pimpl->gpu_total_bytes = 0;
    pimpl->gpu_free_after_load_bytes = 0;
    pimpl->generated_tokens = 0;
    pimpl->generation_seconds = 0.0;
    if (asset_path.empty() || !valid_gpu_policy(pimpl->gpu_policy))
        return false;

    pimpl->load_status = "load_observer_veto";
    if (observer && !observer->proceed(LoadPoint::Backend)) return false;
    // Single visible CUDA ordinal, identical to Core's reservation probe.
    // Neither generic GPU discovery nor an implicit split can choose a peer.
    const int requested = pimpl->gpu_policy.layers;
    auto gpu = requested > 0 ? detail::selected_cuda() : nullptr;
    pimpl->gpu_failure = requested && !gpu ? "cuda_unavailable" : "none";
    pimpl->pci = "none";
    if (gpu) {
        ggml_backend_dev_props props{};
        ggml_backend_dev_get_props(gpu, &props);
        const auto memory = detail::observe_device(gpu);
        if (!memory.total_bytes || !memory.free_bytes || memory.free_bytes > memory.total_bytes) {
            pimpl->gpu_failure = "cuda_memory_unavailable";
            gpu = nullptr;
        } else if (props.device_id) {
            pimpl->pci = props.device_id;
        }
    }
    if (gpu) {
        pimpl->gpu_runtime_available = true;
        const char* device_name = ggml_backend_dev_name(gpu);
        if (device_name) pimpl->gpu_device_name = device_name;
        const auto probe = detail::observe_device(gpu);
        pimpl->gpu_free_bytes = probe.free_bytes;
        pimpl->gpu_total_bytes = probe.total_bytes;
    }
    if (requested > 0 && !pimpl->gpu_runtime_available &&
        (observer || !pimpl->gpu_policy.allow_cpu_fallback)) {
        pimpl->load_status = "gpu_backend_unavailable_strict";
        return false;
    }

    if (observer && requested > 0 && gpu &&
        !observer->proceed(LoadPoint::Device, pimpl->gpu_free_bytes, pimpl->gpu_total_bytes)) return false;

    // Unwind partial models and contexts, including a veto after context allocation.
    struct Pending {
        Llama_Engine& engine;
        bool published = false;
        ~Pending() { if (!published) engine.unload_model_asset(); }
    } pending{*this};
    const auto try_load = [this, &asset_path, observer, gpu](int layers) -> bool {
        pimpl->selected[0] = layers ? gpu : nullptr;
        if (layers) pimpl->gpu_failure = "cuda_weights";
        llama_model_params model_params = llama_model_default_params();
        model_params.n_gpu_layers = layers;
        model_params.devices = pimpl->selected;
        model_params.split_mode = LLAMA_SPLIT_MODE_NONE;
        model_params.main_gpu = layers ? 0 : -1;
        if (observer) {
            if (!observer->proceed(LoadPoint::Weights)) return false;
            model_params.progress_callback = [](float, void* opaque) noexcept {
                return static_cast<LoadObserver*>(opaque)->proceed(LoadPoint::Tensor);
            };
            model_params.progress_callback_user_data = observer;
        }
        pimpl->model = llama_model_load_from_file(asset_path.c_str(), model_params);
        if (!pimpl->model) {
            pimpl->load_status = layers ? "gpu_model_load_failed" : "cpu_model_load_failed";
            return false;
        }
        if (observer && !observer->proceed(LoadPoint::Vocabulary)) return false;
        pimpl->vocab = llama_model_get_vocab(pimpl->model);
        if (!pimpl->vocab) {
            pimpl->load_status = "vocabulary_unavailable";
            unload_model_asset();
            return false;
        }
        if (observer && !observer->proceed(LoadPoint::Context)) return false;
        llama_context_params context_params = llama_context_default_params();
        context_params.n_ctx = observer ? observer->context_tokens() : ContextTokens;
        if (!detail::valid_window(context_params.n_ctx, llama_model_n_ctx_train(pimpl->model))) {
            pimpl->load_status = "context_limit";
            return false;
        }
        context_params.offload_kqv = layers > 0;
        context_params.op_offload = layers > 0;
        if (layers) {
            pimpl->gpu_failure = "cuda_device_mismatch";
#if NANSHE_WITH_CUDA
            if (llama_model_n_devices(pimpl->model) != 1 ||
                llama_model_get_device(pimpl->model, 0) != gpu) return false;
            auto& work = pimpl->work;
            work.device = gpu;
            work.blocks = llama_model_n_layer(pimpl->model);
            if (work.blocks <= 0 || work.blocks == INT_MAX) return false;
            work.expected = std::min(layers, work.blocks + 1);
            context_params.cb_eval = detail::CudaWork::observe;
            context_params.cb_eval_user_data = &work;
            pimpl->gpu_failure = "cuda_context";
#else
            return false;
#endif
        }
        context_params.n_batch = BatchTokens;
        context_params.n_ubatch = BatchTokens;
        context_params.n_threads = static_cast<int32_t>(pimpl->threads);
        if (observer || pimpl->threads != 4) context_params.n_threads_batch = static_cast<int32_t>(pimpl->threads);
        pimpl->context = llama_init_from_model(pimpl->model, context_params);
        if (!pimpl->context) {
            pimpl->load_status = layers ? "gpu_context_load_failed" : "cpu_context_load_failed";
            unload_model_asset();
            return false;
        }
        if (layers) {
            pimpl->gpu_failure = "cuda_placement";
            const auto buffers = usage();
            if (!buffers.breakdown || !buffers.device_model || !buffers.device_total ||
                !buffers.total_vram || buffers.free_vram > buffers.total_vram) return false;
            pimpl->gpu_failure = "none";
        }
        pimpl->configured_layers = layers;
        pimpl->model_layers = llama_model_n_layer(pimpl->model);
        return true;
    };

    const bool attempt_gpu = requested > 0 && pimpl->gpu_runtime_available;
    if (try_load(attempt_gpu ? requested : 0)) {
        if (gpu) {
            pimpl->gpu_free_after_load_bytes = detail::observe_device(gpu).free_bytes;
        }
        if (observer && !observer->proceed(LoadPoint::Ready, pimpl->gpu_free_after_load_bytes,
                                           pimpl->gpu_total_bytes)) return false;
        pimpl->cpu_fallback_used = requested > 0 && !attempt_gpu;
        pimpl->load_status = pimpl->cpu_fallback_used
            ? "cpu_fallback_gpu_unavailable" : (attempt_gpu ? "gpu_requested_loaded" : "cpu_loaded");
        pimpl->resident.store(pimpl->model);
        pimpl->load_serial.fetch_add(1);
        pending.published = true;
        return true;
    }
    // A failed placement may already own both a context and model.
    unload_model_asset();
    if (!observer && attempt_gpu && pimpl->gpu_policy.allow_cpu_fallback && try_load(0)) {
        if (gpu) {
            pimpl->gpu_free_after_load_bytes = detail::observe_device(gpu).free_bytes;
        }
        pimpl->cpu_fallback_used = true;
        pimpl->load_status = "cpu_fallback_after_gpu_load_failure";
        pimpl->resident.store(pimpl->model);
        pimpl->load_serial.fetch_add(1);
        pending.published = true;
        return true;
    }
    if (pimpl->gpu_failure == "cuda_placement" || pimpl->gpu_failure == "cuda_device_mismatch")
        pimpl->load_status = "cuda_placement_failed";
    return false;
}

nanshe::core::ModelResidency Llama_Engine::residency() const noexcept {
    nanshe::core::ModelResidency r;
    r.reported = true;
    r.model = pimpl->resident.load();
    r.loaded = r.model != nullptr;
    r.load_serial = pimpl->load_serial.load();
    r.unload_count = pimpl->unload_count.load();
    return r;
}

void Llama_Engine::unload_model_asset() {
    if (pimpl->model) {
        if (pimpl->resident.exchange(nullptr)) pimpl->load_status = "unloaded";
        // Includes disposal of unpublished weights after observer veto.
        pimpl->unload_count.fetch_add(1);
    }
    if (pimpl->context) {
        llama_free(pimpl->context);
        pimpl->context = nullptr;
    }
    if (pimpl->model) {
        llama_model_free(pimpl->model);
        pimpl->model = nullptr;
    }
    pimpl->vocab = nullptr;
    pimpl->selected[0] = nullptr;
    pimpl->work = {};
    pimpl->configured_layers = pimpl->model_layers = 0;
    pimpl->has_last_result = false;
    pimpl->generated_tokens = 0;
    pimpl->generation_seconds = 0.0;
}

std::string Llama_Engine::predict_next_sequence(const std::string& input) {
    if (input.empty() || input.size() > MaxInputBytes) {
        return "Error: Prompt must contain 1 to 1024 UTF-8 bytes.";
    }
    return predict_impl(input, false);
}

bool Llama_Engine::set_thread_count(std::uint32_t threads) noexcept {
    if (pimpl->model || threads == 0 || threads > 64) return false;
    pimpl->threads = threads;
    return true;
}
std::uint32_t Llama_Engine::thread_count() const noexcept { return pimpl->threads; }

nanshe::core::BackendKind Llama_Engine::backend_kind() const noexcept {
    // Requested/configured layers are NOT evidence of offload (actual_gpu_layers=UNVERIFIED).
    return pimpl->configured_layers > 0 ? nanshe::core::BackendKind::Unverified : nanshe::core::BackendKind::Cpu;
}

std::string Llama_Engine::last_generation_summary() const {
    return pimpl->has_last_result ? nanshe::core::describe_result(pimpl->last_result) : std::string("no generation yet");
}

TypedTurnRequest Llama_Engine::legacy_request() {
    TypedTurnRequest r;
    r.intent = nanshe::core::TaskIntent::QuickChat;
    r.planner = [](std::uint32_t prompt_tokens, std::uint32_t runtime_context, std::uint32_t) {
        return nanshe::core::legacy_plan(prompt_tokens, runtime_context, MaxOutputBytes);
    };
    return r;
}

std::string Llama_Engine::predict_impl(const std::string& input, bool parse_special) {
    return legacy_text(generate_formatted(input, parse_special, legacy_request()));
}

// Phase 1 (no KV mutation): tokenize the exact formatted prompt and run the planner on the
// ACTUAL token count. Used per history window so the window can be chosen for output room.
struct Llama_Engine::PreparedTurn {
    bool admitted = false;
    bool stage = false;
    EngineTurn refusal;
    std::vector<llama_token> tokens;
    nanshe::core::TurnPlan plan;
    std::uint32_t n_ctx = 0;
};

Llama_Engine::PreparedTurn Llama_Engine::prepare_formatted(const std::string& input, bool parse_special,
                                                           const TypedTurnRequest& request) {
    using namespace nanshe::core;
    PreparedTurn prepared;
    const BackendKind backend = backend_kind();
    auto record = [&](EngineTurn t) {
        prepared.refusal = std::move(t);
        return std::move(prepared);
    };
    if (!pimpl->context || !pimpl->vocab || !request.planner)
        return record(refused_turn("Error: Engine not ready.", InferenceFailureCode::ModelUnavailable,
                                   DiagnosticCode::UnsupportedProfile, request.intent, backend));
    if (!chat::permissible_inference_prompt_bytes(input.size(), parse_special))
        return record(refused_turn("Error: Formatted prompt is too large.", InferenceFailureCode::InvalidInput,
                                   DiagnosticCode::BadInput, request.intent, backend));

    // The token count can exceed the number of characters for special models;
    // respect llama_tokenize's negative required-capacity return value.
    std::vector<llama_token> tokens(input.size() + 8U);
    const auto tokenize = [&](std::vector<llama_token>& output) {
        return llama_tokenize(
            pimpl->vocab, input.data(), static_cast<int32_t>(input.size()),
            output.data(), static_cast<int32_t>(output.size()), true, parse_special);
    };
    int32_t count = tokenize(tokens);
    if (count < 0) {
        const auto required = -static_cast<std::int64_t>(count);
        if (required <= 0 || required > llama_n_ctx(pimpl->context))
            return record(refused_turn("Error: Prompt token count exceeds model context.", InferenceFailureCode::ContextLimit,
                                       DiagnosticCode::None, request.intent, backend));
        tokens.resize(static_cast<std::size_t>(required));
        count = tokenize(tokens);
    }
    if (count <= 0 || static_cast<std::size_t>(count) > tokens.size())
        return record(refused_turn("Error: Cannot tokenize prompt.", InferenceFailureCode::BackendError,
                                   DiagnosticCode::BadInput, request.intent, backend));
    tokens.resize(static_cast<std::size_t>(count));

    const auto n_ctx = llama_n_ctx(pimpl->context);
    const auto train = llama_model_n_ctx_train(pimpl->model);
    const TurnPlan plan = request.planner(static_cast<std::uint32_t>(count), n_ctx,
                                          train > 0 ? static_cast<std::uint32_t>(train) : 0u);
    if (!plan.admitted) {
        const bool context = plan.failure == InferenceFailureCode::ContextLimit;
        auto denied = refused_turn(context ? "Error: Prompt leaves insufficient context." : "Error: Formatted prompt is too large.",
                                   plan.failure == InferenceFailureCode::None ? InferenceFailureCode::InvalidInput : plan.failure,
                                   plan.diagnostic, request.intent, backend);
        denied.result.counters.refused_input = static_cast<std::uint32_t>(count);
        return record(std::move(denied));
    }
    prepared.admitted = true;
    prepared.tokens = std::move(tokens);
    prepared.plan = plan;
    prepared.n_ctx = n_ctx;
    return prepared;
}

EngineTurn Llama_Engine::generate_formatted(const std::string& input, bool parse_special,
                                            const TypedTurnRequest& request) {
    PreparedTurn prepared = prepare_formatted(input, parse_special, request);
    return run_prepared(prepared, request);
}

// Phase 2: prefill + the portable GenerationTurn loop for an admitted prepared turn.
EngineTurn Llama_Engine::run_prepared(PreparedTurn& prepared, const TypedTurnRequest& request) {
    using namespace nanshe::core;
    const SteadyMonoClock clock;
    const std::uint64_t started = clock.now_ms();
    pimpl->generated_tokens = 0;
    pimpl->generation_seconds = 0.0;
    auto& work = pimpl->work;
    work.prefill_layers = work.decode_layers = 0;
    work.rejected = false;
    const BackendKind backend = backend_kind();
    std::uint32_t evaluated = 0;
    bool uncertain = false;
    auto record = [&](EngineTurn t) {
        t.result.counters.evaluated_input = evaluated;
        t.result.counters.uncertain_batch = uncertain;
        t.result.timings.total_ms = clock.now_ms() - started;
        pimpl->last_result = t.result;
        pimpl->has_last_result = true;
        return t;
    };
    if (!prepared.admitted) return record(std::move(prepared.refusal));
    const std::vector<llama_token>& tokens = prepared.tokens;
    const auto count = static_cast<int32_t>(tokens.size());
    const auto n_ctx = prepared.n_ctx;
    const TurnPlan& plan = prepared.plan;

    // No history or KV state is shared across separate requests.
    llama_memory_clear(llama_get_memory(pimpl->context), true);
    detail::Batch batch(BatchTokens);
    auto failed = [&](const char* legacy) {
        EngineTurn t;
        t.result.outcome = TurnOutcome::Failed;
        t.result.stop = StopReason::DecodeError;
        t.result.check = StructureCheck::NotRun;
        t.result.failure = InferenceFailureCode::BackendError;
        t.result.intent = request.intent;
        t.result.backend = backend;
        t.result.counters.prompt_tokens = static_cast<std::uint32_t>(count);
        t.result.counters.context_tokens = n_ctx;
        t.legacy_error = legacy;
        return record(std::move(t));
    };
    if (!batch.valid()) return failed("Error: Cannot allocate decode batch.");

    // A resident pressure probe also renews its non-revivable reservation.
    // One 512-token CPU decode can outlive that reservation. Keep the physical
    // allocation unchanged, but yield to the owner between smaller logical
    // batches. Never call the observer from a llama kernel or a second thread.
    const bool governed_cpu = backend == BackendKind::Cpu && request.pressure && *request.pressure;
    const bool phased = prepared.stage && governed_cpu && plan.intent == TaskIntent::QuickChat;
    std::uint32_t completed_batches = 0;
    std::uint64_t longest_batch_ms = 0;
    auto phase_description = [&](std::uint64_t decode_deadline) {
        auto text = describe_plan(plan);
        if (prepared.stage && request.pressure && *request.pressure) {
            text += " threads=" + std::to_string(pimpl->threads) +
                    " prefill_batches=" + std::to_string(completed_batches) +
                    " max_batch_ms=" + std::to_string(longest_batch_ms) +
                    " turn_deadline_ms=" + std::to_string(plan.deadline_ms) +
                    " decode_deadline_ms=" + std::to_string(decode_deadline);
        }
        return text;
    };
    // CUDA kernels cannot be interrupted by the CPU abort callback. Bound
    // work between host cancellation, deadline and reservation checks.
    std::size_t quantum = (governed_cpu || work.device) ? 64u : BatchTokens;
    // A slow completed slice can only shorten later slices. This is a polling
    // target, never a new deadline or authority to renew an expired lease.
    constexpr std::uint64_t TargetSliceMs = 4000;
    auto interrupted = [&](StopReason reason) {
        EngineTurn t;
        t.result.outcome = reason == StopReason::Cancelled ? TurnOutcome::Cancelled : TurnOutcome::Failed;
        t.result.stop = reason;
        t.result.check = StructureCheck::NotRun;
        t.result.intent = request.intent;
        t.result.backend = backend;
        t.result.counters.prompt_tokens = static_cast<std::uint32_t>(count);
        t.result.counters.context_tokens = n_ctx;
        t.result.timings.prefill_ms = clock.now_ms() - started;
        t.result.plan = phase_description(0);
        return record(std::move(t));
    };
    auto stop = [&]() {
        if (request.cancel && request.cancel->load()) return StopReason::Cancelled;
        if (plan.deadline_ms && clock.now_ms() >= plan.deadline_ms) return StopReason::Deadline;
        if (request.pressure && *request.pressure && (*request.pressure)()) return StopReason::ResourcePressure;
        return StopReason::None;
    };
    struct AbortGuard {
        llama_context* ctx;
        const std::atomic<bool>* cancel;
        std::uint64_t deadline;
        AbortGuard(llama_context* c, const std::atomic<bool>* flag, std::uint64_t end)
            : ctx(c), cancel(flag), deadline(end) {
            // The kernel callback never allocates, reads files or re-enters the loader.
            if (flag || end)
                llama_set_abort_callback(ctx, [](void* data) noexcept {
                    const auto& g = *static_cast<const AbortGuard*>(data);
                    return (g.cancel && g.cancel->load()) ||
                           (g.deadline && SteadyMonoClock{}.now_ms() >= g.deadline);
                }, this);
        }
        ~AbortGuard() { llama_set_abort_callback(ctx, nullptr, nullptr); }
        AbortGuard(const AbortGuard&) = delete;
        AbortGuard& operator=(const AbortGuard&) = delete;
    };
    {   // the abort callback covers prefill only; generation stops at token boundaries
        const AbortGuard abort_guard(pimpl->context, request.cancel, plan.deadline_ms);
        for (std::size_t offset = 0; offset < tokens.size();) {
            if (auto reason = stop(); reason != StopReason::None) return interrupted(reason);
            const auto take = std::min<std::size_t>(
                quantum, tokens.size() - offset);
            detail::fill_prefill(batch, tokens, offset, take);
            const auto slice_start = (governed_cpu || work.device) ? clock.now_ms() : 0;
            const int32_t decoded = work.execute(pimpl->context, batch.value, true,
                                                 offset + take == tokens.size());
            if (governed_cpu || work.device) longest_batch_ms = std::max(longest_batch_ms, clock.now_ms() - slice_start);
            if (decoded == 0) {
                evaluated += static_cast<std::uint32_t>(take);
                ++completed_batches;
            }
            else uncertain = true;
            if (auto reason = stop(); reason != StopReason::None) return interrupted(reason);
            if (decoded != 0) {
                return failed(work.rejected ? "Error: CUDA prefill placement unconfirmed."
                                            : "Error: Cannot decode prompt.");
            }
            offset += take;
            if ((governed_cpu || work.device) && offset < tokens.size()) {
                const auto elapsed = clock.now_ms() - slice_start;
                if (elapsed > TargetSliceMs)
                    quantum = std::max<std::size_t>(1, static_cast<std::size_t>(
                        take * TargetSliceMs / elapsed));
            }
        }
    }
    const std::uint64_t prefill_done = clock.now_ms();

    detail::Sampler sampler(llama_sampler_init_greedy(), &llama_sampler_free);
    if (!sampler) return failed("Error: Sampler unavailable.");

    // Measure generated output, not prompt prefill. This is per-request wall
    // time including token sampling/decode; no GPU-only speed attribution.
    detail::LlamaTokenBackend port(pimpl->context, pimpl->vocab, sampler.get(), batch, MaxOutputBytes, work);
    const std::uint32_t capacity = std::min<std::uint32_t>(n_ctx, plan.context_tokens == 0 ? n_ctx : plan.context_tokens);
    const auto limits = phased ? detail::decode_limits(plan, prefill_done) : plan.limits();
    GenerationTurn turn(port, clock, static_cast<std::uint32_t>(count), capacity, limits);
    EngineTurn out;
    turn.set_preview(request.preview);
    out.result = run_generation_turn(turn, plan.continuation(), request.intent, backend, request.cancel, request.pressure);
    if (work.prefill_layers && !work.rejected && out.result.counters.sampled)
        out.result.backend = BackendKind::VerifiedCuda;
    out.result.timings.prefill_ms = prefill_done - started;
    out.result.plan = phase_description(limits.deadline_ms);
    if (out.result.stop == StopReason::DecodeError)
        out.legacy_error = work.rejected ? "Error: CUDA decode placement unconfirmed." :
                           port.sample_failed ? "Error: Invalid token sampled." : "Error: Cannot decode next token.";
    else if (out.result.stop == StopReason::OutputBytes)
        out.legacy_error = "Error: Response exceeds maximum size.";
    else if (out.result.stop == StopReason::InvalidOutput)
        out.legacy_error = "Error: Model output is not valid UTF-8.";
    pimpl->generated_tokens = static_cast<int>(out.result.counters.accepted);
    pimpl->generation_seconds = static_cast<double>(out.result.timings.decode_ms) / 1000.0;
    return record(std::move(out));
}

std::string Llama_Engine::predict_granite_single_turn(const std::string& user) {
    if (!pimpl->model || !pimpl->context || !pimpl->vocab) {
        return "Error: Engine not ready.";
    }
    if (user.empty() || user.size() > chat::MaxUserBytes) {
        return "Error: Chat input must contain 1 to 1024 UTF-8 bytes.";
    }

    const auto model_meta = [this](const char* name) -> std::string {
        char value[256]{};
        const int32_t length = llama_model_meta_val_str(
            pimpl->model, name, value, sizeof(value));
        if (length <= 0 || static_cast<std::size_t>(length) >= sizeof(value)) {
            return {};
        }
        return std::string(value);
    };
    const char* template_text = llama_model_chat_template(pimpl->model, nullptr);
    if (!template_text || !chat::supports_granite33_text_profile(
            model_meta("general.architecture"),
            model_meta("general.basename"), template_text)) {
        return "Error: Unsupported Granite 3.3 chat metadata.";
    }

    std::string formatted;
    if (!chat::format_single_user_turn(chat::DefaultSystem, user, formatted)) {
        return "Error: Chat text rejected by bounded Granite formatter.";
    }

    // Verify our deliberately limited one-turn encoding against the pinned
    // llama.cpp builtin, never attempt to interpret arbitrary Jinja ourselves.
    const std::string system(chat::DefaultSystem);
    const llama_chat_message turns[2] = {
        {"system", system.c_str()},
        {"user", user.c_str()}
    };
    const int32_t needed = llama_chat_apply_template(
        "granite", turns, 2, true, nullptr, 0);
    if (needed <= 0 || static_cast<std::size_t>(needed) != formatted.size()) {
        return "Error: Pinned Granite template encoding mismatch.";
    }
    std::string reference(static_cast<std::size_t>(needed), '\0');
    const int32_t wrote = llama_chat_apply_template(
        "granite", turns, 2, true, reference.data(), needed);
    if (wrote != needed || reference != formatted) {
        return "Error: Pinned Granite template encoding mismatch.";
    }

    // The formatted role markers must be parsed as vocabulary special tokens.
    return predict_impl(formatted, true);
}


std::string Llama_Engine::predict_granite_history(
    const std::vector<nanshe::core::ConversationHistory::Message>& turns) {
    return legacy_text(generate_granite_history(turns, legacy_request()));
}

EngineTurn Llama_Engine::generate_granite_history(
    const std::vector<nanshe::core::ConversationHistory::Message>& turns, const TypedTurnRequest& request) {
    using Role = nanshe::core::ConversationHistory::Role;
    using nanshe::core::InferenceFailureCode;
    using nanshe::core::DiagnosticCode;
    const auto refuse = [&](const char* legacy, InferenceFailureCode f, DiagnosticCode d) {
        return refused_turn(legacy, f, d, request.intent, backend_kind());
    };
    if (!pimpl->model || !pimpl->context || !pimpl->vocab)
        return refuse("Error: Engine not ready.", InferenceFailureCode::ModelUnavailable, DiagnosticCode::UnsupportedProfile);
    const auto meta = [this](const char* name) -> std::string {
        char value[256]{};
        const int32_t count = llama_model_meta_val_str(
            pimpl->model, name, value, sizeof(value));
        if (count <= 0 || static_cast<std::size_t>(count) >= sizeof(value))
            return {};
        return std::string(value);
    };
    const char* templ = llama_model_chat_template(pimpl->model, nullptr);
    if (!templ || !chat::supports_granite33_text_profile(
            meta("general.architecture"), meta("general.basename"), templ))
        return refuse("Error: Unsupported Granite 3.3 chat metadata.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);
    if (turns.empty() || turns.back().role != Role::User)
        return refuse("Error: Pending user turn required.", InferenceFailureCode::InvalidInput, DiagnosticCode::BadInput);

    // Retry a token-overflowing prompt with oldest complete pairs removed, and (adaptive) keep
    // removing them while replayed history starves the answer of output room. The newest
    // pending user is never removed. Actual history is unchanged.
    std::optional<PreparedTurn> best;
    std::uint32_t best_omitted = 0;
    for (std::size_t begin = 0; begin < turns.size(); begin += 2) {
        std::vector<nanshe::core::ConversationHistory::Message> window(
            turns.begin() + static_cast<std::ptrdiff_t>(begin), turns.end());
        std::string formatted;
        if (!chat::format_history(chat::DefaultSystem, window, formatted)) {
            if (window.size() >= 3) continue;
            return refuse("Error: Granite history contains unsupported text or size.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsafeLiteral);
        }
        const std::string system(chat::DefaultSystem);
        std::vector<llama_chat_message> ref;
        ref.reserve(window.size() + 1);
        ref.push_back({"system", system.c_str()});
        for (const auto& message : window) {
            ref.push_back({
                message.role == Role::User ? "user" : "assistant",
                message.text.c_str()
            });
        }
        const int count = static_cast<int>(ref.size());
        const int32_t required = llama_chat_apply_template(
            "granite", ref.data(), count, true, nullptr, 0);
        if (required <= 0 || static_cast<std::size_t>(required) != formatted.size())
            return refuse("Error: Pinned Granite template encoding mismatch.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);
        std::string reference(static_cast<std::size_t>(required), '\0');
        const int32_t written = llama_chat_apply_template(
            "granite", ref.data(), count, true, reference.data(), required);
        if (written != required || reference != formatted)
            return refuse("Error: Pinned Granite template encoding mismatch.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);

        PreparedTurn prepared = prepare_formatted(formatted, true, request);
        if (!prepared.admitted) {
            if (prepared.refusal.result.failure == InferenceFailureCode::ContextLimit && window.size() >= 3) continue;
            if (best) break;
            return run_prepared(prepared, request);
        }
        const auto omitted = static_cast<std::uint32_t>(begin / 2);
        const bool enough = request.desired_output_tokens == 0 ||
                            prepared.plan.total_tokens >= request.desired_output_tokens;
        if (!best || prepared.plan.total_tokens > best->plan.total_tokens) {
            best = std::move(prepared);
            best_omitted = omitted;
        }
        if (enough || window.size() < 3) break;
    }
    if (best) {
        EngineTurn answer = run_prepared(*best, request);
        answer.result.context_pairs_omitted = best_omitted;
        return answer;
    }
    return refuse("Error: Granite prompt cannot fit model context.", InferenceFailureCode::ContextLimit, DiagnosticCode::None);
}

std::string Llama_Engine::predict_qwen4_history(
    const std::vector<nanshe::core::ConversationHistory::Message>& turns) {
    return legacy_text(generate_qwen4_history(turns, legacy_request()));
}

EngineTurn Llama_Engine::generate_qwen4_history(
    const std::vector<nanshe::core::ConversationHistory::Message>& turns, const TypedTurnRequest& request) {
    using Role = nanshe::core::ConversationHistory::Role;
    using nanshe::core::InferenceFailureCode;
    using nanshe::core::DiagnosticCode;
    const auto refuse = [&](const char* legacy, InferenceFailureCode f, DiagnosticCode d) {
        return refused_turn(legacy, f, d, request.intent, backend_kind());
    };
    if (!pimpl->model || !pimpl->context || !pimpl->vocab)
        return refuse("Error: Engine not ready.", InferenceFailureCode::ModelUnavailable, DiagnosticCode::UnsupportedProfile);
    if (turns.empty() || turns.back().role != Role::User)
        return refuse("Error: Pending user turn required.", InferenceFailureCode::InvalidInput, DiagnosticCode::BadInput);
    const auto meta = [this](const char* key) -> std::string {
        char buffer[256]{};
        const int32_t length = llama_model_meta_val_str(
            pimpl->model, key, buffer, sizeof(buffer));
        return length > 0 && static_cast<std::size_t>(length) < sizeof(buffer)
            ? std::string(buffer,static_cast<std::size_t>(length))
            : std::string{};
    };
    const auto architecture = meta("general.architecture");
    // This is NOT a synonym for the Granite 3.3 formatter. Only
    // Qwen-family GGUFs with a model-native template are eligible.
    if (architecture.rfind("qwen",0) != 0)
        return refuse("Error: Unsupported Qwen4 chat metadata.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);
    const char* templ = llama_model_chat_template(pimpl->model,nullptr);
    if (!templ || !*templ)
        return refuse("Error: Qwen4 native chat template is unavailable.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);
    std::optional<PreparedTurn> best;
    std::uint32_t best_omitted = 0;
    for (std::size_t begin = 0; begin < turns.size(); begin += 2) {
        std::vector<llama_chat_message> messages;
        messages.reserve(turns.size() - begin + 1);
        const std::string system(chat::DefaultSystem);
        messages.push_back({"system",system.c_str()});
        bool valid=true;
        for (std::size_t i=begin;i<turns.size();++i) {
            const auto expected=(i%2==0) ? Role::User : Role::Assistant;
            if (turns[i].role!=expected || turns[i].text.size()>chat::MaxUserBytes ||
                !chat::safe_literal_text(turns[i].text)) {
                valid=false;break;
            }
            messages.push_back({
                expected == Role::User ? "user" : "assistant",
                turns[i].text.c_str()
            });
        }
        if (!valid)
            return refuse("Error: Qwen4 native chat template is unavailable.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsafeLiteral);
        const int32_t needed=llama_chat_apply_template(
            templ,messages.data(),static_cast<int>(messages.size()),
            true,nullptr,0);
        if (needed<=0)
            return refuse("Error: Qwen4 native chat template is unavailable.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);
        if (static_cast<std::size_t>(needed)>chat::MaxHistoryFormattedBytes) {
            if (turns.size()-begin>1) continue; // Remove only completed pairs.
            if (best) break;
            return refuse("Error: Qwen4 prompt cannot fit model context.", InferenceFailureCode::ContextLimit, DiagnosticCode::None);
        }
        std::string formatted(static_cast<std::size_t>(needed),'\0');
        if (llama_chat_apply_template(
            templ,messages.data(),static_cast<int>(messages.size()),true,
            formatted.data(),needed)!=needed)
            return refuse("Error: Qwen4 native chat template is unavailable.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);
        PreparedTurn prepared=prepare_formatted(formatted,true,request);
        if (!prepared.admitted) {
            if (prepared.refusal.result.failure == InferenceFailureCode::ContextLimit && turns.size()-begin>1) continue;
            if (best) break;
            return run_prepared(prepared, request);
        }
        const auto omitted = static_cast<std::uint32_t>(begin / 2);
        const bool enough = request.desired_output_tokens == 0 ||
                            prepared.plan.total_tokens >= request.desired_output_tokens;
        if (!best || prepared.plan.total_tokens > best->plan.total_tokens) {
            best = std::move(prepared);
            best_omitted = omitted;
        }
        if (enough || turns.size()-begin<=1) break;
    }
    if (best) {
        EngineTurn answer = run_prepared(*best, request);
        answer.result.context_pairs_omitted = best_omitted;
        return answer;
    }
    return refuse("Error: Qwen4 prompt cannot fit model context.", InferenceFailureCode::ContextLimit, DiagnosticCode::None);
}

EngineTurn Llama_Engine::generate_stage(std::string_view system, std::string_view user,
                                        const TypedTurnRequest& request, bool qwen_native_template) {
    using nanshe::core::InferenceFailureCode;
    using nanshe::core::DiagnosticCode;
    const auto refuse = [&](const char* legacy, InferenceFailureCode f, DiagnosticCode d) {
        return refused_turn(legacy, f, d, request.intent, backend_kind());
    };
    if (!pimpl->model || !pimpl->context || !pimpl->vocab)
        return refuse("Error: Engine not ready.", InferenceFailureCode::ModelUnavailable, DiagnosticCode::UnsupportedProfile);
    if (system.empty() || user.empty() || system.size() > chat::MaxSystemBytes ||
        user.size() > chat::MaxStageUserBytes || !chat::safe_literal_text(system) || !chat::safe_literal_text(user))
        return refuse("Error: Stage text is unsupported or too large.", InferenceFailureCode::InvalidInput, DiagnosticCode::UnsafeLiteral);
    const auto meta = [this](const char* key) -> std::string {
        char buffer[256]{};
        const int32_t length = llama_model_meta_val_str(pimpl->model, key, buffer, sizeof(buffer));
        return length > 0 && static_cast<std::size_t>(length) < sizeof(buffer)
            ? std::string(buffer, static_cast<std::size_t>(length)) : std::string{};
    };
    const std::string sys(system), usr(user);
    const llama_chat_message messages[2] = {{"system", sys.c_str()}, {"user", usr.c_str()}};
    const char* templ = llama_model_chat_template(pimpl->model, nullptr);
    std::string formatted;
    if (!qwen_native_template) {
        if (!templ || !chat::supports_granite33_text_profile(meta("general.architecture"), meta("general.basename"), templ))
            return refuse("Error: Unsupported Granite 3.3 chat metadata.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);
        if (!chat::format_stage_turn(system, user, formatted))
            return refuse("Error: Stage text is unsupported or too large.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsafeLiteral);
        const int32_t required = llama_chat_apply_template("granite", messages, 2, true, nullptr, 0);
        if (required <= 0 || static_cast<std::size_t>(required) != formatted.size())
            return refuse("Error: Pinned Granite template encoding mismatch.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);
        std::string reference(static_cast<std::size_t>(required), '\0');
        if (llama_chat_apply_template("granite", messages, 2, true, reference.data(), required) != required || reference != formatted)
            return refuse("Error: Pinned Granite template encoding mismatch.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);
    } else {
        if (meta("general.architecture").rfind("qwen", 0) != 0 || !templ || !*templ)
            return refuse("Error: Unsupported Qwen4 chat metadata.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);
        const int32_t needed = llama_chat_apply_template(templ, messages, 2, true, nullptr, 0);
        if (needed <= 0 || static_cast<std::size_t>(needed) > chat::MaxHistoryFormattedBytes)
            return refuse("Error: Qwen4 stage prompt cannot be formatted.", InferenceFailureCode::ContextLimit, DiagnosticCode::None);
        formatted.assign(static_cast<std::size_t>(needed), '\0');
        if (llama_chat_apply_template(templ, messages, 2, true, formatted.data(), needed) != needed)
            return refuse("Error: Qwen4 native chat template is unavailable.", InferenceFailureCode::FormatRejected, DiagnosticCode::UnsupportedProfile);
    }
    PreparedTurn prepared = prepare_formatted(formatted, true, request);
    prepared.stage = true;
    return run_prepared(prepared, request);   // fresh KV: no state shared with any other request
}

std::size_t Llama_Engine::get_memory_footprint() const {
    // Lower bound only: excludes context, backend buffers and possible GPU memory.
    return pimpl->model ? static_cast<std::size_t>(llama_model_size(pimpl->model)) : 0;
}

void Llama_Engine::clear_compute_state() {
    if (pimpl->context) {
        llama_memory_clear(llama_get_memory(pimpl->context), true);
    }
}

} // namespace nanshe::engine::llama

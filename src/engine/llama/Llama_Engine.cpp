// Llama.cpp bridge: bounded single-turn CPU inference (no agent tools).
#include <engine/llama/Llama_Engine.h>
#include <engine/llama/Granite33TextChat.h>
#include <core/GenerationTurn.h>
#include <optional>
#include <llama.h>
#ifdef NANSHE_PACKET_MEMORY
#include <llama-ext.h>
#endif
#include <ggml-backend.h>
// OpenBSD's pre-existing nanshe-d directly compiles this translation unit.
#ifndef NANSHE_WITH_CUDA
#define NANSHE_WITH_CUDA 0
#endif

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

// Backend has one process lifetime, not one init/free pair per engine instance.
struct BackendLifetime {
    BackendLifetime() { llama_backend_init(); }
    ~BackendLifetime() { llama_backend_free(); }
};
void ensure_backend() {
    static BackendLifetime backend;
    (void) backend;
}

struct Batch {
    explicit Batch(int32_t capacity) : value(llama_batch_init(capacity, 0, 1)) {}
    ~Batch() { llama_batch_free(value); }
    Batch(const Batch&) = delete;
    Batch& operator=(const Batch&) = delete;
    llama_batch value;
    bool valid() const {
        return value.token != nullptr && value.pos != nullptr &&
               value.n_seq_id != nullptr && value.seq_id != nullptr &&
               value.logits != nullptr;
    }
};

using Sampler = std::unique_ptr<llama_sampler, decltype(&llama_sampler_free)>;

std::string token_piece(const llama_vocab* vocab, llama_token token) {
    char small[256];
    const int32_t written = llama_token_to_piece(
        vocab, token, small, static_cast<int32_t>(sizeof(small)), 0, false);
    if (written >= 0) {
        return std::string(small, static_cast<std::size_t>(written));
    }
    const auto needed = static_cast<std::size_t>(-static_cast<std::int64_t>(written));
    if (needed == 0 || needed > MaxOutputBytes) return {};
    std::vector<char> buffer(needed);
    const int32_t count = llama_token_to_piece(
        vocab, token, buffer.data(), static_cast<int32_t>(buffer.size()), 0, false);
    if (count < 0 || static_cast<std::size_t>(count) > buffer.size()) return {};
    return std::string(buffer.data(), static_cast<std::size_t>(count));
}

// llama.cpp adapter for the portable GenerationTurn loop (adaptive checkpoint 01).
struct LlamaTokenBackend final : nanshe::core::ITokenBackend {
    LlamaTokenBackend(llama_context* c, const llama_vocab* v, llama_sampler* s, Batch& b)
        : context(c), vocab(v), sampler(s), batch(b) {}
    llama_context* context;
    const llama_vocab* vocab;
    llama_sampler* sampler;
    Batch& batch;
    bool sample_failed = false;
    bool sample(std::int32_t& token) override {
        const llama_token t = llama_sampler_sample(sampler, context, -1);
        if (t < 0) { sample_failed = true; return false; }
        token = t;
        return true;
    }
    bool end_of_generation(std::int32_t token) const override { return llama_vocab_is_eog(vocab, token); }
    bool piece(std::int32_t token, std::string& out) override { out = token_piece(vocab, token); return true; }
    bool decode(std::int32_t token, std::uint32_t position) override {
        batch.value.n_tokens = 1;
        batch.value.token[0] = token;
        batch.value.pos[0] = static_cast<llama_pos>(position);
        batch.value.n_seq_id[0] = 1;
        batch.value.seq_id[0][0] = 0;
        batch.value.logits[0] = 1;
        return llama_decode(context, batch.value) == 0;
    }
};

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
    ensure_backend();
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
    out << " actual_gpu_layers=UNVERIFIED"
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
    return out.str();
}

bool Llama_Engine::load_model_asset(const std::string& asset_path) {
    return load_supervised(asset_path, nullptr);
}

namespace {
ggml_backend_dev_t selected_cuda() {
#if NANSHE_WITH_CUDA
    if (!llama_supports_gpu_offload()) return nullptr;
    auto reg = ggml_backend_reg_by_name("CUDA");
    if (!reg || !ggml_backend_reg_dev_count(reg)) return nullptr;
    auto dev = ggml_backend_reg_dev_get(reg, 0);
    return dev && ggml_backend_dev_type(dev) == GGML_BACKEND_DEVICE_TYPE_GPU ? dev : nullptr;
#else
    return nullptr;
#endif
}
}
ModelUsage Llama_Engine::probe_cuda() {
    ModelUsage use;
    ensure_backend();
    if (auto dev = selected_cuda()) {
        size_t available = 0, total = 0;
        ggml_backend_dev_memory(dev, &available, &total);
        use.device = true;
        use.free_vram = available;
        use.total_vram = total;
    }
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
    auto device = pimpl->selected[0];
    if (device) {
        size_t available = 0, total = 0;
        ggml_backend_dev_memory(device, &available, &total);
        use.free_vram = available;
        use.total_vram = total;
        use.device = true;
    }
#ifdef NANSHE_PACKET_MEMORY
    // Pinned vendor extension. Report the allocated buffers separately from
    // logical tensor size and occupied sequence positions.
    for (const auto& entry : llama_get_memory_breakdown(pimpl->context)) {
        const auto& mb = entry.second;
        use.model += mb.model;
        use.context += mb.context;
        use.compute += mb.compute;
        if (device && ggml_backend_buft_get_device(entry.first) == device &&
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

    if (observer && !observer->proceed(LoadPoint::Backend)) return false;
    const bool gpu_supported = pimpl->cuda_compiled && llama_supports_gpu_offload();
    // An available GPU backend is necessary but NOT evidence of actual
    // offloaded model layers; rely on llama.cpp's native per-layer logs.
    ggml_backend_dev_t gpu = gpu_supported
        ? ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU)
        : nullptr;
    pimpl->selected[0] = nullptr;
    if (observer) {
        // Pin a single real CUDA device. The generic GPU class may contain
        // non-CUDA backends. An explicit CPU request gets an empty device list.
        gpu = pimpl->gpu_policy.layers > 0 ? selected_cuda() : nullptr;
        pimpl->selected[0] = gpu;
    }
    if (gpu) {
        pimpl->gpu_runtime_available = true;
        const char* device_name = ggml_backend_dev_name(gpu);
        if (device_name) pimpl->gpu_device_name = device_name;
        ggml_backend_dev_memory(gpu, &pimpl->gpu_free_bytes,
                                &pimpl->gpu_total_bytes);
    }
    const int requested = pimpl->gpu_policy.layers;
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
    const auto try_load = [this, &asset_path, observer](int layers) -> bool {
        llama_model_params model_params = llama_model_default_params();
        model_params.n_gpu_layers = layers;
        if (observer) {
            model_params.devices = pimpl->selected;
            model_params.split_mode = LLAMA_SPLIT_MODE_NONE;
            model_params.main_gpu = layers ? 0 : -1;
            if (!observer->proceed(LoadPoint::Weights)) return false;
            model_params.progress_callback = [](float, void* opaque) noexcept {
                return static_cast<LoadObserver*>(opaque)->proceed(LoadPoint::Tensor);
            };
            model_params.progress_callback_user_data = observer;
        }
        pimpl->model = llama_model_load_from_file(asset_path.c_str(), model_params);
        if (!pimpl->model) return false;
        if (observer && !observer->proceed(LoadPoint::Vocabulary)) return false;
        pimpl->vocab = llama_model_get_vocab(pimpl->model);
        if (!pimpl->vocab) {
            unload_model_asset();
            return false;
        }
        if (observer && !observer->proceed(LoadPoint::Context)) return false;
        llama_context_params context_params = llama_context_default_params();
        context_params.n_ctx = observer ? observer->context_tokens() : ContextTokens;
        if (context_params.n_ctx < 256 || context_params.n_ctx > ContextTokens) return false;
        if (observer && !layers) {
            context_params.offload_kqv = false;
            context_params.op_offload = false;
        }
        context_params.n_batch = BatchTokens;
        context_params.n_ubatch = BatchTokens;
        context_params.n_threads = static_cast<int32_t>(pimpl->threads);
        if (observer || pimpl->threads != 4) context_params.n_threads_batch = static_cast<int32_t>(pimpl->threads);
        pimpl->context = llama_init_from_model(pimpl->model, context_params);
        if (!pimpl->context) {
            unload_model_asset();
            return false;
        }
        pimpl->configured_layers = layers;
        pimpl->model_layers = llama_model_n_layer(pimpl->model);
        return true;
    };

    const bool attempt_gpu = requested > 0 && pimpl->gpu_runtime_available;
    if (try_load(attempt_gpu ? requested : 0)) {
        if (gpu) {
            std::size_t total_after=0;
            ggml_backend_dev_memory(gpu, &pimpl->gpu_free_after_load_bytes,
                                    &total_after);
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
    if (!observer && attempt_gpu && pimpl->gpu_policy.allow_cpu_fallback && try_load(0)) {
        if (gpu) {
            std::size_t total_after=0;
            ggml_backend_dev_memory(gpu, &pimpl->gpu_free_after_load_bytes,
                                    &total_after);
        }
        pimpl->cpu_fallback_used = true;
        pimpl->load_status = "cpu_fallback_after_gpu_load_failure";
        pimpl->resident.store(pimpl->model);
        pimpl->load_serial.fetch_add(1);
        pending.published = true;
        return true;
    }
    pimpl->load_status = attempt_gpu ? "gpu_model_or_context_load_failed"
                                    : "cpu_model_or_context_load_failed";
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
        pimpl->resident.store(nullptr);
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
        if (required <= 0 || required > ContextTokens)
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
    Batch batch(BatchTokens);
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

    // Cancellation during prefill (NANSHE-INTERRUPTIBLE-INFERENCE-M01). On ERIDU CPU a long
    // prompt takes 20-26 s to prefill, before the first token boundary. Each 512-token batch
    // is a checkpoint, and llama.cpp's abort callback lets the CPU backend stop inside a batch.
    // The KV state left by an aborted batch is cleared at the start of the next request.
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
        t.result.plan = describe_plan(plan);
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
                BatchTokens, tokens.size() - offset);
            for (std::size_t i = 0; i < take; ++i) {
                const auto index = offset + i;
                batch.value.token[i] = tokens[index];
                batch.value.pos[i] = static_cast<llama_pos>(index);
                batch.value.n_seq_id[i] = 1;
                batch.value.seq_id[i][0] = 0;
                batch.value.logits[i] = (index + 1 == tokens.size()) ? 1 : 0;
            }
            batch.value.n_tokens = static_cast<int32_t>(take);
            const int32_t decoded = llama_decode(pimpl->context, batch.value);
            if (decoded == 0) evaluated += static_cast<std::uint32_t>(take);
            else uncertain = true;
            if (auto reason = stop(); reason != StopReason::None) return interrupted(reason);
            if (decoded != 0) {
                return failed("Error: Cannot decode prompt.");
            }
            offset += take;
        }
    }
    const std::uint64_t prefill_done = clock.now_ms();

    Sampler sampler(llama_sampler_init_greedy(), &llama_sampler_free);
    if (!sampler) return failed("Error: Sampler unavailable.");

    // Measure generated output, not prompt prefill. This is per-request wall
    // time including token sampling/decode; no GPU-only speed attribution.
    LlamaTokenBackend port(pimpl->context, pimpl->vocab, sampler.get(), batch);
    const std::uint32_t capacity = std::min<std::uint32_t>(n_ctx, plan.context_tokens == 0 ? n_ctx : plan.context_tokens);
    GenerationTurn turn(port, clock, static_cast<std::uint32_t>(count), capacity, plan.limits());
    EngineTurn out;
    turn.set_preview(request.preview);
    out.result = run_generation_turn(turn, plan.continuation(), request.intent, backend, request.cancel, request.pressure);
    out.result.timings.prefill_ms = prefill_done - started;
    out.result.plan = describe_plan(plan);
    if (out.result.stop == StopReason::DecodeError)
        out.legacy_error = port.sample_failed ? "Error: Invalid token sampled." : "Error: Cannot decode next token.";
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

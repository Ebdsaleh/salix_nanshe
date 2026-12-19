// Llama.cpp bridge: bounded single-turn CPU inference (no agent tools).
#include <engine/llama/Llama_Engine.h>
#include <engine/llama/Granite33TextChat.h>
#include <llama.h>
#include <ggml-backend.h>
// OpenBSD's pre-existing nanshe-d directly compiles this translation unit.
#ifndef NANSHE_WITH_CUDA
#define NANSHE_WITH_CUDA 0
#endif

#include <algorithm>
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
constexpr int32_t MaxGeneratedTokens = 128;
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

} // namespace

struct Llama_Engine::Pimpl {
    llama_model* model = nullptr;
    llama_context* context = nullptr;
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

    const bool gpu_supported = pimpl->cuda_compiled && llama_supports_gpu_offload();
    // An available GPU backend is necessary but NOT evidence of actual
    // offloaded model layers; rely on llama.cpp's native per-layer logs.
    ggml_backend_dev_t gpu = gpu_supported
        ? ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU)
        : nullptr;
    if (gpu) {
        pimpl->gpu_runtime_available = true;
        const char* device_name = ggml_backend_dev_name(gpu);
        if (device_name) pimpl->gpu_device_name = device_name;
        ggml_backend_dev_memory(gpu, &pimpl->gpu_free_bytes,
                                &pimpl->gpu_total_bytes);
    }
    const int requested = pimpl->gpu_policy.layers;
    if (requested > 0 && !pimpl->gpu_runtime_available &&
        !pimpl->gpu_policy.allow_cpu_fallback) {
        pimpl->load_status = "gpu_backend_unavailable_strict";
        return false;
    }

    const auto try_load = [this, &asset_path](int layers) -> bool {
        llama_model_params model_params = llama_model_default_params();
        model_params.n_gpu_layers = layers;
        pimpl->model = llama_model_load_from_file(asset_path.c_str(), model_params);
        if (!pimpl->model) return false;
        pimpl->vocab = llama_model_get_vocab(pimpl->model);
        if (!pimpl->vocab) {
            unload_model_asset();
            return false;
        }
        llama_context_params context_params = llama_context_default_params();
        context_params.n_ctx = ContextTokens;
        context_params.n_batch = BatchTokens;
        context_params.n_ubatch = BatchTokens;
        context_params.n_threads = 4;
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
        pimpl->cpu_fallback_used = requested > 0 && !attempt_gpu;
        pimpl->load_status = pimpl->cpu_fallback_used
            ? "cpu_fallback_gpu_unavailable" : (attempt_gpu ? "gpu_requested_loaded" : "cpu_loaded");
        return true;
    }
    if (attempt_gpu && pimpl->gpu_policy.allow_cpu_fallback && try_load(0)) {
        if (gpu) {
            std::size_t total_after=0;
            ggml_backend_dev_memory(gpu, &pimpl->gpu_free_after_load_bytes,
                                    &total_after);
        }
        pimpl->cpu_fallback_used = true;
        pimpl->load_status = "cpu_fallback_after_gpu_load_failure";
        return true;
    }
    pimpl->load_status = attempt_gpu ? "gpu_model_or_context_load_failed"
                                    : "cpu_model_or_context_load_failed";
    return false;
}

void Llama_Engine::unload_model_asset() {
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

std::string Llama_Engine::predict_impl(const std::string& input, bool parse_special) {
    pimpl->generated_tokens = 0;
    pimpl->generation_seconds = 0.0;
    if (!pimpl->context || !pimpl->vocab) return "Error: Engine not ready.";
    if (!chat::permissible_inference_prompt_bytes(input.size(), parse_special)) {
        return "Error: Formatted prompt is too large.";
    }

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
        if (required <= 0 || required > ContextTokens) {
            return "Error: Prompt token count exceeds model context.";
        }
        tokens.resize(static_cast<std::size_t>(required));
        count = tokenize(tokens);
    }
    if (count <= 0 || static_cast<std::size_t>(count) > tokens.size()) {
        return "Error: Cannot tokenize prompt.";
    }
    tokens.resize(static_cast<std::size_t>(count));

    const auto n_ctx = llama_n_ctx(pimpl->context);
    if (n_ctx == 0 || static_cast<std::uint64_t>(count) +
                          MaxGeneratedTokens >= n_ctx) {
        return "Error: Prompt leaves insufficient context.";
    }

    // No history or KV state is shared across separate requests.
    llama_memory_clear(llama_get_memory(pimpl->context), true);
    Batch batch(BatchTokens);
    if (!batch.valid()) return "Error: Cannot allocate decode batch.";

    for (std::size_t offset = 0; offset < tokens.size();) {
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
        if (llama_decode(pimpl->context, batch.value) != 0) {
            return "Error: Cannot decode prompt.";
        }
        offset += take;
    }

    Sampler sampler(llama_sampler_init_greedy(), &llama_sampler_free);
    if (!sampler) return "Error: Sampler unavailable.";

    std::string result;
    // Measure generated output, not prompt prefill. This is per-request wall
    // time including token sampling/decode; no GPU-only speed attribution.
    const auto decode_start=std::chrono::steady_clock::now();
    for (int32_t generated = 0; generated < MaxGeneratedTokens; ++generated) {
        const llama_token token = llama_sampler_sample(
            sampler.get(), pimpl->context, -1);
        if (token < 0) return "Error: Invalid token sampled.";
        if (llama_vocab_is_eog(pimpl->vocab, token)) break;

        const std::string piece = token_piece(pimpl->vocab, token);
        if (piece.size() > MaxOutputBytes - result.size()) {
            return "Error: Response exceeds maximum size.";
        }
        result += piece;
        ++pimpl->generated_tokens;

        if (generated + 1 == MaxGeneratedTokens) break;
        batch.value.n_tokens = 1;
        batch.value.token[0] = token;
        batch.value.pos[0] = static_cast<llama_pos>(tokens.size()) + generated;
        batch.value.n_seq_id[0] = 1;
        batch.value.seq_id[0][0] = 0;
        batch.value.logits[0] = 1;
        if (llama_decode(pimpl->context, batch.value) != 0) {
            return "Error: Cannot decode next token.";
        }
    }
    pimpl->generation_seconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now()-decode_start).count();
    return result;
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
    using Role = nanshe::core::ConversationHistory::Role;
    if (!pimpl->model || !pimpl->context || !pimpl->vocab)
        return "Error: Engine not ready.";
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
        return "Error: Unsupported Granite 3.3 chat metadata.";
    if (turns.empty() || turns.back().role != Role::User)
        return "Error: Pending user turn required.";

    // Retry a token-overflowing prompt with oldest complete pairs removed.
    // The newest pending user is never removed. Actual history is unchanged.
    for (std::size_t begin = 0; begin < turns.size(); begin += 2) {
        std::vector<nanshe::core::ConversationHistory::Message> window(
            turns.begin() + static_cast<std::ptrdiff_t>(begin), turns.end());
        std::string formatted;
        if (!chat::format_history(chat::DefaultSystem, window, formatted)) {
            if (window.size() >= 3) continue;
            return "Error: Granite history contains unsupported text or size.";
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
            return "Error: Pinned Granite template encoding mismatch.";
        std::string reference(static_cast<std::size_t>(required), '\0');
        const int32_t written = llama_chat_apply_template(
            "granite", ref.data(), count, true, reference.data(), required);
        if (written != required || reference != formatted)
            return "Error: Pinned Granite template encoding mismatch.";

        const std::string answer = predict_impl(formatted, true);
        if ((answer == "Error: Prompt leaves insufficient context." ||
             answer == "Error: Prompt token count exceeds model context.") &&
            window.size() >= 3) continue;
        return answer;
    }
    return "Error: Granite prompt cannot fit model context.";
}

std::string Llama_Engine::predict_qwen4_history(
    const std::vector<nanshe::core::ConversationHistory::Message>& turns) {
    using Role = nanshe::core::ConversationHistory::Role;
    if (!pimpl->model || !pimpl->context || !pimpl->vocab)
        return "Error: Engine not ready.";
    if (turns.empty() || turns.back().role != Role::User)
        return "Error: Pending user turn required.";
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
        return "Error: Unsupported Qwen4 chat metadata.";
    const char* templ = llama_model_chat_template(pimpl->model,nullptr);
    if (!templ || !*templ)
        return "Error: Qwen4 native chat template is unavailable.";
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
        if (!valid) return "Error: Qwen4 native chat template is unavailable.";
        const int32_t needed=llama_chat_apply_template(
            templ,messages.data(),static_cast<int>(messages.size()),
            true,nullptr,0);
        if (needed<=0)
            return "Error: Qwen4 native chat template is unavailable.";
        if (static_cast<std::size_t>(needed)>chat::MaxHistoryFormattedBytes) {
            if (turns.size()-begin>1) continue; // Remove only completed pairs.
            return "Error: Qwen4 prompt cannot fit model context.";
        }
        std::string formatted(static_cast<std::size_t>(needed),'\0');
        if (llama_chat_apply_template(
            templ,messages.data(),static_cast<int>(messages.size()),true,
            formatted.data(),needed)!=needed)
            return "Error: Qwen4 native chat template is unavailable.";
        const auto answer=predict_impl(formatted,true);
        if ((answer=="Error: Prompt leaves insufficient context." ||
             answer=="Error: Prompt token count exceeds model context.") &&
            turns.size()-begin>1) continue;
        return answer;
    }
    return "Error: Qwen4 prompt cannot fit model context.";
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

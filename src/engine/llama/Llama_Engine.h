/* src/engine/llama/Llama_Engine.h */
#ifndef SALIX_NANSHE_LLAMA_ENGINE_H
#define SALIX_NANSHE_LLAMA_ENGINE_H

#include <core/IEngine.h>
#include <engine/llama/GpuOffloadPolicy.h>
#include <string>
#include <string_view>
#include <memory>
#include <vector>
#include <core/ConversationHistory.h>
#include <core/GenerationOutcome.h>
#include <core/InferencePlanner.h>
#include <core/ITypedEngine.h>
#include <atomic>
#include <cstdint>
#include <functional>


namespace nanshe::engine::llama {
    // Adaptive checkpoint 01/05: one typed request for the worker-owned turn. The planner
    // callback receives the ACTUAL tokenized prompt length and runtime/training context and
    // returns the immutable plan (or a refusal). Cancel/pressure are observed at token
    // boundaries; a blocked backend call is not pre-empted.
    struct TypedTurnRequest {
        nanshe::core::TaskIntent intent = nanshe::core::TaskIntent::QuickChat;
        std::function<nanshe::core::TurnPlan(std::uint32_t prompt_tokens, std::uint32_t runtime_context,
                                             std::uint32_t training_context)> planner;
        const std::atomic<bool>* cancel = nullptr;
        const std::function<bool()>* pressure = nullptr;
        // Output room wanted for this turn (adaptive CP08). When replayed history leaves the
        // plan less than this, the oldest COMPLETE pairs are left out of this turn's prompt
        // (the newest user turn is always kept; stored history is unchanged) until the plan
        // reaches it; otherwise the window with the most room wins. 0 keeps the historical
        // first-admitted-window behaviour.
        std::uint32_t desired_output_tokens = 0;
        const std::function<void(std::string_view)>* preview = nullptr;
    };
    struct EngineTurn {
        nanshe::core::GenerationResult result;
        std::string legacy_error;    // exact historical "Error: ..." text for legacy callers
    };
    // Optional synchronous load checkpoints. The caller retains ownership until return.
    // No callback is retained by the engine. Returning false vetoes publication.
    enum class LoadPoint { Backend, Device, Weights, Tensor, Vocabulary, Context, Ready };
    // Instantaneous backend allocation counts, never a process RSS estimate.
    struct ModelUsage {
        std::uint64_t tensor_bytes = 0, model = 0, context = 0, compute = 0;
        std::uint64_t device_model = 0, device_total = 0, free_vram = 0, total_vram = 0;
        std::uint32_t context_tokens = 0, batch_tokens = 0, kv_positions = 0;
        bool breakdown = false, device = false;
    };
    struct LoadObserver {
        virtual std::uint32_t context_tokens() const noexcept { return 2048; }
        virtual bool proceed(LoadPoint point, std::uint64_t free_bytes = 0,
                             std::uint64_t total_bytes = 0) noexcept = 0;
        virtual ~LoadObserver() = default;
    };
    class Llama_Engine : public nanshe::core::IEngine {
    public:
        Llama_Engine();
        ~Llama_Engine() override;

        // Configure before load. A failed or unsupported GPU request does not
        // silently fall back to CPU unless the operator explicitly requested it.
        bool set_gpu_offload_policy(const GpuOffloadPolicy& selected) noexcept;
        std::string backend_diagnostics() const;
        std::string last_generation_metrics() const;
        // IEngine Contract
        bool load_model_asset(const std::string& asset_path) override;
        // Query only on the owning thread, between backend calls.
        ModelUsage usage() const;
        static ModelUsage probe_cuda();
        bool load_supervised(const std::string& asset_path, LoadObserver* observer);
        void unload_model_asset() override;
        // Loaded-model identity for residency checks (any thread).
        nanshe::core::ModelResidency residency() const noexcept;
        std::string predict_next_sequence(const std::string& input_text) override;
        // A separate, fail-closed Granite 3.3 text-only instruction probe.
        // No tools, conversation persistence, or arbitrary Jinja evaluation.
        std::string predict_granite_single_turn(const std::string& user_text);
        std::string predict_granite_history(
            const std::vector<nanshe::core::ConversationHistory::Message>& turns);
        // Only the selected Qwen4 profile may use the GGUF's native chat
        // template. No user-supplied template/script is evaluated by Nanshe.
        std::string predict_qwen4_history(
            const std::vector<nanshe::core::ConversationHistory::Message>& turns);
        // Typed variants (same formatting/template checks as the legacy ones).
        EngineTurn generate_granite_history(
            const std::vector<nanshe::core::ConversationHistory::Message>& turns, const TypedTurnRequest& request);
        EngineTurn generate_qwen4_history(
            const std::vector<nanshe::core::ConversationHistory::Message>& turns, const TypedTurnRequest& request);
        EngineTurn generate_formatted(const std::string& formatted, bool parse_special, const TypedTurnRequest& request);
        // Internal BICP stage turn: trusted system + bounded literal user data, no history.
        // Granite uses the pinned formatter (cross-checked against llama.cpp); Qwen uses the
        // model-native template. Planned on actual tokens; refused when it cannot fit.
        EngineTurn generate_stage(std::string_view system, std::string_view user,
                                  const TypedTurnRequest& request, bool qwen_native_template);
        // Before load only (1..64). Default 4 preserves the historical configuration.
        bool set_thread_count(std::uint32_t threads) noexcept;
        std::uint32_t thread_count() const noexcept;
        nanshe::core::BackendKind backend_kind() const noexcept;
        std::string last_generation_summary() const;
        size_t get_memory_footprint() const override;
        void clear_compute_state() override;
    
    private:
        struct PreparedTurn;
        PreparedTurn prepare_formatted(const std::string& formatted, bool parse_special, const TypedTurnRequest& request);
        EngineTurn run_prepared(PreparedTurn& prepared, const TypedTurnRequest& request);
        std::string predict_impl(const std::string& input_text, bool parse_special);
        static TypedTurnRequest legacy_request();
        struct Pimpl;
        std::unique_ptr<Pimpl> pimpl;

    };


}  // namespace nanshe::engine::llama 


#endif

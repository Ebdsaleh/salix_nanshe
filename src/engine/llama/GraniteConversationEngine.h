#ifndef SALIX_NANSHE_GRANITE_CONVERSATION_ENGINE_H
#define SALIX_NANSHE_GRANITE_CONVERSATION_ENGINE_H

#include <core/ConversationHistory.h>
#include <core/IEngine.h>
#include <core/ITypedEngine.h>
#include <engine/llama/Llama_Engine.h>
#include <engine/llama/GpuOffloadPolicy.h>
#include <core/GenerationOutcome.h>
#include <core/InferencePlanner.h>
#include <atomic>
#include <functional>
#include <string>

namespace nanshe::engine::llama {

// One local in-memory Granite conversation, exclusively worker-owned.
// No multi-client sessions, authentication, tools or listener.
enum class ConversationModelProfile { Granite33, Qwen4 };

// Adaptive options for one conversation turn. `adaptive == false` reproduces the historical
// budget exactly (128 tokens, no continuation) while still reporting typed stop reasons.
struct ConversationTurnOptions {
    bool adaptive = false;
    nanshe::core::TaskIntent intent = nanshe::core::TaskIntent::QuickChat;
    nanshe::core::PlannerPolicy policy{};
    std::uint64_t client_max_body_bytes = 0;     // 0 = service ceiling
    std::uint64_t client_deadline_ms = 0;        // absolute SteadyMonoClock ms, 0 = none
    std::uint32_t resource_token_ceiling = 0;    // governor ceiling, 0 = none
    const std::atomic<bool>* cancel = nullptr;
    const std::function<bool()>* pressure = nullptr;
    std::string* plan_description = nullptr;     // receives describe_plan() of the admitted plan
    const std::function<void(std::string_view)>* preview = nullptr;
};

class GraniteConversationEngine final : public nanshe::core::IEngine, public nanshe::core::ITypedEngine {
public:
    explicit GraniteConversationEngine(
        ConversationModelProfile profile = ConversationModelProfile::Granite33,
        GpuOffloadPolicy offload = {});
    bool load_model_asset(const std::string& path) override;
    bool load_supervised(const std::string& path, LoadObserver& observer) {
        history_.clear();
        return model_.load_supervised(path, &observer);
    }
    ModelUsage usage() const { return model_.usage(); }
    std::string backend_diagnostics() const;
    void unload_model_asset() override;
    std::string predict_next_sequence(const std::string& input) override;
    // Typed turn: full body is delivered; history gets a bounded replay projection
    // (Completed: full or excerpt; Partial: marked incomplete; Cancelled/Failed/Refused:
    // rolled back). Never throws for model outcomes.
    nanshe::core::GenerationResult generate(const std::string& input, const ConversationTurnOptions& options);
    // ITypedEngine (worker): typed outcome, adaptive or legacy budget, cooperative cancellation.
    nanshe::core::GenerationResult generate_turn(std::string_view prompt,
                                                 const nanshe::core::TypedTurnOptions& options) override;
    // BICP stage (worker submit_stage): stateless, adaptive-planned, never touches history_.
    nanshe::core::GenerationResult generate_stage(std::string_view system, std::string_view user,
                                                  const nanshe::core::TypedTurnOptions& options) override;
    // One finished staged exchange -> history (bounded projection; transactional).
    bool record_turn(std::string_view user, std::string_view assistant, bool partial) override;
    nanshe::core::ModelResidency residency() const noexcept override { return model_.residency(); }
    bool set_thread_count(std::uint32_t threads) noexcept { return model_.set_thread_count(threads); }
    std::string last_generation_summary() const { return model_.last_generation_summary(); }
    std::size_t get_memory_footprint() const override;
    void clear_compute_state() override;
    // Restore only validated complete conversation pairs BEFORE the worker
    // takes ownership. No model inference, IO, or implicit persistence.
    bool restore_conversation(const nanshe::core::ConversationHistory& source);
private:
    ConversationModelProfile profile_ = ConversationModelProfile::Granite33;
    Llama_Engine model_;
    nanshe::core::ConversationHistory history_;
};

} // namespace nanshe::engine::llama
#endif

#ifndef SALIX_NANSHE_GRANITE_CONVERSATION_ENGINE_H
#define SALIX_NANSHE_GRANITE_CONVERSATION_ENGINE_H

#include <core/ConversationHistory.h>
#include <core/IEngine.h>
#include <engine/llama/Llama_Engine.h>
#include <engine/llama/GpuOffloadPolicy.h>
#include <string>

namespace nanshe::engine::llama {

// One local in-memory Granite conversation, exclusively worker-owned.
// No multi-client sessions, authentication, tools or listener.
enum class ConversationModelProfile { Granite33, Qwen4 };
class GraniteConversationEngine final : public nanshe::core::IEngine {
public:
    explicit GraniteConversationEngine(
        ConversationModelProfile profile = ConversationModelProfile::Granite33,
        GpuOffloadPolicy offload = {});
    bool load_model_asset(const std::string& path) override;
    std::string backend_diagnostics() const;
    void unload_model_asset() override;
    std::string predict_next_sequence(const std::string& input) override;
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

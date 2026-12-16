#include <engine/llama/GraniteConversationEngine.h>
#include <engine/llama/Granite33TextChat.h>
#include <core/InferenceFailure.h>
#include <stdexcept>
#include <utility>

namespace nanshe::engine::llama {

GraniteConversationEngine::GraniteConversationEngine()
    : history_(nanshe::core::ConversationHistory::Limits{4, 1024, 4096}) {}

bool GraniteConversationEngine::load_model_asset(const std::string& path) {
    history_.clear();
    return model_.load_model_asset(path);
}

void GraniteConversationEngine::unload_model_asset() {
    history_.clear();
    model_.unload_model_asset();
}

std::string GraniteConversationEngine::predict_next_sequence(
    const std::string& input) {
    // Preserve even oldest pairs that append_user might otherwise evict
    // if actual generation fails or the reply cannot be stored.
    auto before = history_;
    if (!history_.append_user(input))
        throw nanshe::core::InferenceFailure(nanshe::core::InferenceFailureCode::InvalidInput);
    try {
        const std::string answer =
            model_.predict_granite_history(history_.snapshot());
        // Legacy Llama errors use string prefixes: strictly DEV-only.
        // A typed inference-result adapter is still future work.
        using Error = nanshe::core::InferenceFailure;
        using Code = nanshe::core::InferenceFailureCode;
        if (answer.compare(0, 7, "Error: ") == 0) {
            // The original llama bridge reports strings rather than typed
            // outcomes. Classify only known fixed errors; expose NO payload.
            if (answer == "Error: Engine not ready.")
                throw Error(Code::ModelUnavailable);
            if (answer == "Error: Prompt leaves insufficient context." ||
                answer == "Error: Prompt token count exceeds model context." ||
                answer == "Error: Granite prompt cannot fit model context.")
                throw Error(Code::ContextLimit);
            if (answer == "Error: Granite history contains unsupported text or size." ||
                answer == "Error: Pinned Granite template encoding mismatch.")
                throw Error(Code::FormatRejected);
            throw Error(Code::BackendError);
        }
        if (answer.empty()) throw Error(Code::EmptyOutput);
        if (answer.size() > 1024) throw Error(Code::OutputTooLarge);
        if (!chat::safe_literal_text(answer))
            throw Error(Code::UnsafeOutput);
        if (!history_.append_assistant(answer))
            throw Error(Code::OutputTooLarge);
        return answer;
    } catch (...) {
        history_ = std::move(before);
        throw;
    }
}

std::size_t GraniteConversationEngine::get_memory_footprint() const {
    return model_.get_memory_footprint();
}

void GraniteConversationEngine::clear_compute_state() {
    // Context/KV reset does not erase semantic conversation history.
    model_.clear_compute_state();
}

} // namespace nanshe::engine::llama

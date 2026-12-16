#include <engine/llama/GraniteConversationEngine.h>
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
        throw std::runtime_error("conversation input rejected");
    try {
        const std::string answer =
            model_.predict_granite_history(history_.snapshot());
        // Legacy Llama errors use string prefixes: strictly DEV-only.
        // A typed inference-result adapter is still future work.
        if (answer.empty() || answer.compare(0, 7, "Error: ") == 0 ||
            answer.find('<') != std::string::npos ||
            !history_.append_assistant(answer))
            throw std::runtime_error("conversation generation failed");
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

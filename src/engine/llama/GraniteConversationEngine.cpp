#include <engine/llama/GraniteConversationEngine.h>
#include <engine/llama/Granite33TextChat.h>
#include <core/InferenceFailure.h>
#include <stdexcept>
#include <iostream>
#include <utility>

namespace nanshe::engine::llama {

GraniteConversationEngine::GraniteConversationEngine(
    ConversationModelProfile profile, GpuOffloadPolicy offload)
    : profile_(profile),
      history_(nanshe::core::ConversationHistory::Limits{4, 1024, 4096}) {
    if (!model_.set_gpu_offload_policy(offload))
        throw std::invalid_argument("Invalid GPU offload policy");
}
std::string GraniteConversationEngine::backend_diagnostics() const {
    return model_.backend_diagnostics();
}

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
            profile_ == ConversationModelProfile::Qwen4
                ? model_.predict_qwen4_history(history_.snapshot())
                : model_.predict_granite_history(history_.snapshot());
        // Legacy Llama errors use string prefixes: strictly DEV-only.
        // A typed inference-result adapter is still future work.
        using Error = nanshe::core::InferenceFailure;
        using Code = nanshe::core::InferenceFailureCode;
        // Only token counts/latency: never persist prompts, model replies,
        // local path contents or retrieved evidence in backend metrics.
        if (answer.compare(0, 7, "Error: ") != 0)
            std::cerr << "[Nanshe] generation " << model_.last_generation_metrics()
                      << '\n';
        if (answer.compare(0, 7, "Error: ") == 0) {
            // The original llama bridge reports strings rather than typed
            // outcomes. Classify only known fixed errors; expose NO payload.
            if (answer == "Error: Engine not ready.")
                throw Error(Code::ModelUnavailable);
            if (answer == "Error: Prompt leaves insufficient context." ||
                answer == "Error: Prompt token count exceeds model context." ||
                answer == "Error: Granite prompt cannot fit model context." ||
                answer == "Error: Qwen4 prompt cannot fit model context.")
                throw Error(Code::ContextLimit);
            if (answer == "Error: Granite history contains unsupported text or size." ||
                answer == "Error: Pinned Granite template encoding mismatch." ||
                answer == "Error: Unsupported Qwen4 chat metadata." ||
                answer == "Error: Qwen4 native chat template is unavailable.")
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


bool GraniteConversationEngine::restore_conversation(
    const nanshe::core::ConversationHistory& source) {
    if(source.has_pending_user() || source.complete_pairs()>4 ||
       source.bytes_in_use()>4096) return false;
    const auto entries=source.snapshot();
    if(entries.size()%2!=0 || entries.size()>8)return false;
    nanshe::core::ConversationHistory checked({4,1024,4096});
    for(std::size_t i=0;i<entries.size();i+=2) {
        if(entries[i].role!=nanshe::core::ConversationHistory::Role::User ||
           entries[i+1].role!=nanshe::core::ConversationHistory::Role::Assistant ||
           !checked.append_user(entries[i].text) ||
           !checked.append_assistant(entries[i+1].text))return false;
    }
    if(checked.complete_pairs()!=entries.size()/2)return false;
    history_=std::move(checked);
    model_.clear_compute_state();
    return true;
}

std::size_t GraniteConversationEngine::get_memory_footprint() const {
    return model_.get_memory_footprint();
}

void GraniteConversationEngine::clear_compute_state() {
    // Context/KV reset does not erase semantic conversation history.
    model_.clear_compute_state();
}

} // namespace nanshe::engine::llama

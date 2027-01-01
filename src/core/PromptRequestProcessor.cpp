#include <core/PromptRequestProcessor.h>

#include <stdexcept>

namespace nanshe::core {

PromptRequestProcessor::PromptRequestProcessor(
    IEngine& engine, std::size_t max_prompt_bytes)
    : engine_(engine), max_prompt_bytes_(max_prompt_bytes) {
    if (max_prompt_bytes_ == 0) {
        throw std::invalid_argument("max_prompt_bytes must be greater than zero");
    }
}

PromptResult PromptRequestProcessor::process(const std::string& prompt) const {
    if (prompt.empty()) {
        return {PromptStatus::EmptyPrompt, {}};
    }

    if (prompt.size() > max_prompt_bytes_) {
        return {PromptStatus::PromptTooLarge, {}};
    }

    try {
        return {PromptStatus::Ok, engine_.predict_next_sequence(prompt)};
    } catch (...) {
        // Never expose engine exception text through a transport response.
        return {PromptStatus::EngineFailure, {}};
    }
}

} // namespace nanshe::core

// A transport-neutral validation and dispatch seam for future Windows and
// OpenBSD frontends. No model, socket or GPU dependency belongs here.
#ifndef SALIX_NANSHE_PROMPT_REQUEST_PROCESSOR_H
#define SALIX_NANSHE_PROMPT_REQUEST_PROCESSOR_H

#include <cstddef>
#include <string>

#include <core/IEngine.h>

namespace nanshe::core {

enum class PromptStatus {
    Ok,
    EmptyPrompt,
    PromptTooLarge,
    EngineFailure
};

struct PromptResult {
    PromptStatus status;
    std::string text;
};

class PromptRequestProcessor final {
public:
    static constexpr std::size_t DefaultMaxPromptBytes = 1024;

    explicit PromptRequestProcessor(
        IEngine& engine,
        std::size_t max_prompt_bytes = DefaultMaxPromptBytes);

    // Prompt length is counted in UTF-8 bytes, not Unicode code points.
    // Engine exceptions are treated as failures without returning raw diagnostics.
    PromptResult process(const std::string& prompt) const;

private:
    IEngine& engine_;
    std::size_t max_prompt_bytes_;
};

} // namespace nanshe::core
#endif

#pragma once
// Builds ONE bounded prompt for the existing local Granite/Qwen engine from untrusted web
// sources (M01). The engine's accepted limits are respected rather than widened: the whole
// user turn is <= 1024 UTF-8 bytes (Granite33TextChat::MaxUserBytes). Excerpts are selected
// by query-term overlap, sanitised of Granite control-token prefixes and labelled as
// untrusted data. Full URLs and provenance are shown to the operator separately; the
// model cites sources by number.
#include <cstddef>
#include <string>
#include <vector>
namespace nanshe::research {
struct PromptSource {
    unsigned number = 0;
    std::string title, host, text;
};
struct GroundedPrompt {
    bool ok = false;
    std::string text;
    std::vector<unsigned> used;        // source numbers included, in prompt order
    std::string why;                   // reason when !ok
};
GroundedPrompt build_grounded_prompt(const std::string& question, const std::vector<PromptSource>& sources,
                                     std::size_t max_bytes = 1024, std::size_t max_sources = 3);
// Removes model control-token prefixes ("<|", "<fim_", ...), NUL and control characters.
// Query-relevant sentences of `text` (term overlap, document order), <= max_bytes UTF-8.
std::string relevant_excerpt(const std::string& text, const std::string& query, std::size_t max_bytes);
std::string sanitize_for_model(const std::string& text);
// True when the text contains common prompt-injection phrasing (shown as a warning only).
bool looks_like_injection(const std::string& text);
} // namespace nanshe::research

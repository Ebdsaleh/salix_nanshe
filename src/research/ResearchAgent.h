#pragma once
// Automatic research turn: an ordinary question -> route decision -> search -> read -> evidence
// -> cited answer. Portable controller over the existing ResearchSession (DataPacket lane);
// it has no network, file, shell or credential authority of its own. The model is injected and
// can only return text: it never selects URLs, commands or policy. Retrieved text is untrusted.
#include <research/ResearchSession.h>
#include <atomic>
#include <functional>
#include <string>
#include <vector>
namespace nanshe::research {

// ---- routing (transparent rules; no claim of detecting what the model does not know) -------
struct RouteDecision {
    bool research = false;
    bool ambiguous = false;    // no rule matched either way: a model may be asked
    std::string reason;
};
RouteDecision route_question(const std::string& question);
// Model-assisted routing for ambiguous questions: only an exact leading "SEARCH" selects research.
extern const char* const kRouteSystem;
bool parse_model_route(const std::string& reply);
// Keyword queries (most specific first). Only these words leave the machine, never the raw text.
std::vector<std::string> search_queries(const std::string& question);
std::vector<std::string> https_urls(const std::string& question);
// True when the text looks like it carries a password, key or token: never sent to a provider.
bool looks_like_secret(const std::string& question);

// ---- one research turn -----------------------------------------------------------------
enum class AutoStatus {
    Answered,              // model answer whose citations all name a source given to it
    Extracts,              // no usable model answer: cited source passages are returned instead
    Offline, ProviderUnavailable, SearchFailed, NoResults, ReadFailed, InsufficientEvidence, Cancelled
};
const char* auto_status_name(AutoStatus status) noexcept;
struct Citation {
    unsigned number = 0;
    std::string title, url, fetched_utc, digest_hex, passage;
    bool injection_warning = false;
    bool truncated = false, excerpt_clipped = false;   // page cut at the read limit; passage cut
};
struct ModelReply {
    bool ok = false, cancelled = false;
    std::string text, note;   // note: truthful label such as "partial: token budget"
};
// (trusted system instruction, user message with question and untrusted excerpts)
using ModelFn = std::function<ModelReply(const std::string& system, const std::string& user)>;
using ProgressFn = std::function<void(const std::string&)>;
struct AutoResult {
    AutoStatus status = AutoStatus::SearchFailed;
    std::string answer;        // model answer or extracts; empty when there is no sourced answer
    std::string explanation;
    std::string model_note;
    bool model_used = false;
    std::vector<std::string> queries, failures;
    std::vector<Citation> sources;
};
AutoResult run_auto_research(ResearchSession& session, const std::string& question, bool online,
                             const ModelFn& model, const std::atomic<bool>& cancelled,
                             const ProgressFn& progress);
std::string render_auto_result(const AutoResult& result);
// True when every [n] in `answer` is one of `allowed` and there is at least one.
bool citations_valid(const std::string& answer, const std::vector<unsigned>& allowed);
// Best passages of `text` for `question`, document order, <= max_bytes UTF-8.
std::string evidence_passage(const std::string& text, const std::string& question, std::size_t max_bytes);
} // namespace nanshe::research

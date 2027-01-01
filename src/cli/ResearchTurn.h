#pragma once
// Operator glue for one automatic research turn: connects the portable controller to the
// existing InferenceWorker. Research prompts use stateless stage turns, so raw web text never
// enters conversation history; only the question and the answer are recorded.
#include <research/ResearchAgent.h>
#include <core/InferenceWorker.h>
#include <atomic>
#include <functional>
#include <iosfwd>
#include <string>
namespace nanshe::cli {
struct ResearchTurnContext {
    research::ResearchSession* session = nullptr;
    core::InferenceWorker* worker = nullptr;        // null: no model loaded
    const std::function<bool()>* pressure = nullptr;
    std::ostream* out = nullptr;
    bool online = false;
    bool model_route = false;                       // ask the model about ambiguous questions
};
// Returns false when the question should be answered as ordinary local conversation (nothing
// has been sent or printed). Returns true when this turn was handled by research.
bool try_research_turn(const ResearchTurnContext& ctx, const std::string& question,
                       const std::atomic<bool>& cancel, research::AutoResult& result, std::string& reason);
} // namespace nanshe::cli

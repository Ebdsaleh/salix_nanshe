#pragma once
// Bounded multi-source investigation for composite questions (comparisons, several parts):
// deterministic decomposition -> a few searches -> read and deduplicate -> evidence per need
// -> explicit disagreements and gaps -> at most one follow-up pass. No model, no authority
// beyond the given ResearchSession. Coverage and disagreement detection are keyword rules:
// they locate passages, they do not establish that any statement is true.
#include <research/ResearchAgent.h>
#include <chrono>
namespace nanshe::research {

inline constexpr std::size_t kMaxInitialQueries = 4, kMaxFollowUpQueries = 2;
inline constexpr std::size_t kMaxInitialSources = 6, kMaxFollowUpSources = 2, kMaxQuote = 280;

struct Need {
    std::string label;                  // "about SDL3", "migration impact", a question part
    std::string about;                  // subject it is restricted to, or empty
    std::vector<std::string> cues;      // lower-case words; `required` of them must appear
    std::size_t required = 1;
    std::string follow_up;              // query to try if nothing covers it
};
struct Plan {
    bool composite = false;
    std::vector<std::string> subjects;  // compared things, when the question compares
    std::vector<Need> needs;
    std::vector<std::string> queries;   // <= kMaxInitialQueries
};
Plan plan_investigation(const std::string& question);

struct Quote { unsigned source = 0; std::string text; };
struct Finding { std::string need; std::vector<Quote> quotes; };   // empty quotes = missing
struct Claim { unsigned source = 0; std::string value, quote; };
struct Conflict { std::string topic; std::vector<Claim> claims; };

struct Investigation {
    AutoStatus status = AutoStatus::SearchFailed;   // Extracts when there is usable evidence
    std::string explanation;
    Plan plan;
    std::vector<std::string> queries, follow_up_queries, failures;
    std::vector<Citation> sources;      // numbered 1..n; passage = that source's best quotes
    std::vector<Finding> findings;      // one per need, same order
    std::vector<Conflict> conflicts;
    std::size_t duplicates = 0;
    std::string follow_up_reason;       // empty: no second pass
    bool time_limited = false;          // some planned work was not started
};
// `soft_end`: no new search or read batch is started after it (the follow-up needs half of
// the remaining time), so a caller's hard deadline does not discard what was already read.
Investigation run_investigation(ResearchSession& session, const std::string& question, bool online,
                                const std::atomic<bool>& cancelled, const ProgressFn& progress,
                                std::chrono::steady_clock::time_point soft_end);
} // namespace nanshe::research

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
inline constexpr std::size_t kMaxAspects = 5, kMaxSelectionRecords = 24, kMaxEvidenceBytes = 6600;
struct Plan {
    std::string form;                   // how the comparison was phrased, empty if none
    bool implicit_aspects = false;      // aspects supplied for the phrasing, not listed by the asker
    std::vector<std::string> aspects;   // listed aspects ("in rendering, input and audio"), as written
    std::vector<std::string> over_limit;// listed beyond kMaxAspects: never searched for
    bool composite = false;
    std::vector<std::string> subjects;  // compared things, when the question compares
    std::vector<Need> needs;
    std::vector<std::string> queries;   // <= kMaxInitialQueries
};
Plan plan_investigation(const std::string& question);
// Turns "[12]" in quoted web text into "(12)", so that only our own citations use brackets.
std::string without_citation_marks(const std::string& text);

struct Quote { unsigned source = 0; std::string text; };
struct Finding { std::string need; std::vector<Quote> quotes; };   // empty quotes = missing
struct Claim { unsigned source = 0; std::string value, quote; };
struct Conflict { std::string topic; std::vector<Claim> claims; };

// Where one part of the question stands. Keyword association, never a finding of truth.
// Status: supported-by-source, conflicting, missing (a search for it found nothing) or
// not-checked (no search for it was issued).
struct Coverage {
    std::string need, before, after;    // before / after the follow-up pass
    std::vector<unsigned> sources;      // citation numbers of the quotes
    std::vector<std::string> subjects;  // compared things named in those quotes
    std::string origin = "asked";       // asked (listed), implicit (from the phrasing), subject
};
// Why a candidate was or was not used. Features are observable; no reputation score.
struct Selection {
    std::string url, title;
    bool selected = false;
    std::string reason;                 // see README
    unsigned source = 0, pass = 1;      // citation number if cited; retrieval pass
    std::size_t query_terms = 0;        // title and snippet match of the query (weighted)
    std::vector<std::string> aspects;   // parts it is cited for, else hinted by title/snippet
    std::string fetch = "not-attempted";// not-attempted, attempted (no page came back), fetched
};
struct Investigation {
    std::vector<Coverage> coverage;     // one per need, same order, then over-limit aspects
    std::vector<Selection> selection;   // <= kMaxSelectionRecords, cited first
    std::size_t candidates = 0, selection_omitted = 0, evidence_bytes = 0, follow_up_sources = 0;
    std::size_t fetched = 0, attempted_failed = 0, not_attempted = 0;   // reads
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

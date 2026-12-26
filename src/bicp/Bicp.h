#ifndef SALIX_NANSHE_BICP_H
#define SALIX_NANSHE_BICP_H
// Nanshe Bidirectional Inference Construction Pipeline (BICP), first bounded vertical slice.
// Design: DOT NANSHE-BICP-DOT-DESIGN-M01. Commission: NANSHE-BICP-CLI-IMPLEMENT-M01.
//
// BICP reads more operator-selected text, code or already-admitted research text than fits
// one model call. It runs a small, capped number of ORDINARY isolated model calls over exact
// source spans, keeps checked intermediate results in RAM, and synthesises once.
//
// What it does NOT do: enlarge the model's native context window (every call still fits the
// loaded context on its own), share hidden state or KV between calls, grant tools, follow
// instructions found in sources or model output, persist anything, or add a scheduler. Every
// model call goes through the existing single InferenceWorker FIFO, one ready stage at a time.
#include <core/GenerationOutcome.h>
#include <core/GenerationTurn.h>
#include <core/InferencePlanner.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nanshe::bicp {

using Digest = std::array<std::uint8_t, 32>;
using SourceId = std::uint32_t;
using UnitId = std::uint32_t;
using StageId = std::uint32_t;
using TaskId = std::uint64_t;

enum class Error : std::uint8_t {
    None, UnsupportedModality, InputLimit, InvalidEncoding, UnsafeText, Unavailable,
    PermissionDenied, StaleSnapshot, NoEvidence, Budget, Deadline, Cancelled,
    MemoryPressure, Corrupt, Mismatch, Invariant
};
enum class Modality : std::uint8_t { PlainText, Markdown, CxxText, PassiveResearchText };
enum class Phase : std::uint8_t { Survey, Observe, Recheck, Synthesize };
enum class Scope : std::uint8_t { Covered, Qualified, Incomplete, NotAttempted };
enum class Knowledge : std::uint8_t { LiteralQuote, Observation, Interpretation, Conflict, Unknown };
const char* error_name(Error) noexcept;
const char* modality_name(Modality) noexcept;
const char* phase_name(Phase) noexcept;
const char* scope_name(Scope) noexcept;
const char* knowledge_name(Knowledge) noexcept;

Digest sha256(std::string_view bytes) noexcept;
std::string hex(const Digest& d, std::size_t chars = 64);

// Half-open byte interval in one immutable source snapshot; `version` is the snapshot digest.
struct Span {
    SourceId source = 0;
    Digest version{};
    std::uint64_t begin = 0, end = 0;
};

// ---- Sources -----------------------------------------------------------------------------
struct SourceSnapshot {
    SourceId id = 0;
    Modality modality = Modality::PlainText;
    std::string label;     // sanitised display name
    std::string origin;    // provenance only ("local file", or the research URL); never re-fetched
    std::string bytes;     // exact admitted UTF-8, immutable once admitted
    Digest digest{};
    std::vector<std::uint64_t> line_starts;
    std::uint32_t line_count() const noexcept;
    std::uint32_t line_of(std::uint64_t offset) const noexcept;    // 1-based
    std::uint64_t line_begin(std::uint32_t line) const noexcept;
    std::uint64_t line_end(std::uint32_t line) const noexcept;     // after the line's '\n'
};

struct IngressLimits {
    std::uint32_t max_sources = 8;
    std::uint64_t per_source_bytes = 128 * 1024;
    std::uint64_t total_bytes = 512 * 1024;
};

class SourceSet {
public:
    explicit SourceSet(IngressLimits limits = {});
    // Admits exact UTF-8 text only. Rejects binary/container signatures, NUL and other C0
    // control bytes, invalid UTF-8, model control-token text, and anything over the limits.
    Error admit(Modality modality, std::string_view label, std::string_view origin,
                std::string bytes, SourceId* id = nullptr);
    const SourceSnapshot* find(SourceId id) const noexcept;
    const std::vector<std::shared_ptr<const SourceSnapshot>>& all() const noexcept { return sources_; }
    std::size_t size() const noexcept { return sources_.size(); }
    std::uint64_t total_bytes() const noexcept { return total_; }
    // The span's source exists, its version equals the snapshot digest (else StaleSnapshot),
    // begin < end <= size, and both ends fall on UTF-8 character boundaries.
    Error check_span(const Span& span) const noexcept;
    Span lines(SourceId id, std::uint32_t first, std::uint32_t last) const noexcept;  // clamped
    std::string_view view(const Span& span) const noexcept;  // empty unless check_span passes
private:
    IngressLimits limits_;
    std::vector<std::shared_ptr<const SourceSnapshot>> sources_;
    std::uint64_t total_ = 0;
};
std::string sanitize_label(std::string_view name);
// Extension HINT only; admission still validates the bytes.
Modality modality_from_name(std::string_view name) noexcept;

// ---- Deterministic segmentation ----------------------------------------------------------
struct InputUnit {
    UnitId id = 0;
    SourceId source = 0;
    Span core;
    std::optional<Span> overlap;   // a few preceding lines shown as context, never counted twice
    std::uint32_t first_line = 0, last_line = 0;
    bool fragment = false;         // part of one overlong line (split at a UTF-8 boundary)
    std::string heading;           // nearest heading (prose) or first code line, display only
};
struct SegmentLimits {
    std::uint64_t max_unit_bytes = 2400;
    std::uint64_t overlap_bytes = 160;
    std::uint32_t max_units = 32;
};
Error segment(const SourceSet& sources, const SegmentLimits& limits, std::vector<InputUnit>& out);

// ---- Deterministic survey (lexical, NOT a C++ parser) ---------------------------------------
enum class SiteKind : std::uint8_t { Declaration, Definition, Use };
struct SymbolSite {
    std::string name;
    SourceId source = 0;
    std::uint32_t line = 0;
    SiteKind kind = SiteKind::Use;
};
std::vector<SymbolSite> survey_cxx(const SourceSet& sources);
struct KeyFact {
    std::string key, value;    // normalised for comparison
    SourceId source = 0;
    std::uint32_t line = 0;
};
std::vector<KeyFact> survey_facts(const SourceSet& sources);

// ---- Checked RAM-only intermediate artifacts ----------------------------------------------
struct Observation {
    Knowledge kind = Knowledge::Observation;
    std::vector<Span> cites;
    std::string text;
};
struct Artifact {
    TaskId task = 0;
    StageId stage = 0;
    Phase phase = Phase::Observe;
    Digest epoch{};
    std::vector<UnitId> units;
    core::TurnOutcome outcome = core::TurnOutcome::Failed;
    core::StopReason stop = core::StopReason::None;
    std::vector<Observation> observations;
    std::uint32_t rejected = 0;     // reply lines refused by validation
    Digest digest{};                // canonical_digest() of all of the above
};
Digest canonical_digest(const Artifact& a);
std::uint64_t artifact_bytes(const Artifact& a) noexcept;

class ArtifactStore {
public:
    ArtifactStore(TaskId task, const Digest& epoch, std::uint64_t quota_bytes);
    // Atomic publication of a validated immutable artifact: the digest must match its
    // content, task and epoch must match this store, every citation must pass
    // SourceSet::check_span (stale or mismatched snapshots are refused), no duplicate stage,
    // and the RAM quota must hold. Nothing is stored on failure.
    Error put(Artifact a, const SourceSet& sources);
    std::shared_ptr<const Artifact> get(StageId stage) const;
    const std::vector<std::shared_ptr<const Artifact>>& all() const noexcept { return items_; }
    std::size_t erase_source(SourceId source);   // drop artifacts that cite a stale source
    std::uint64_t bytes() const noexcept { return bytes_; }
private:
    TaskId task_;
    Digest epoch_;
    std::uint64_t quota_;
    std::uint64_t bytes_ = 0;
    std::vector<std::shared_ptr<const Artifact>> items_;
};

struct ParseLimits {
    std::uint32_t max_lines = 16;
    std::uint32_t max_line_bytes = 400;
    std::uint32_t max_free_bytes = 600;
};
// Parses an UNTRUSTED stage reply. Tagged lines (OBS/QUOTE/UNKNOWN/CONFLICT) cite line
// ranges; a citation is accepted only where it overlaps a span this stage actually read,
// and a QUOTE must match the cited bytes exactly. Untagged text becomes one Interpretation
// that cites the stage's own read span. Command-like lines are refused, never acted on.
std::vector<Observation> parse_observations(std::string_view body, const SourceSet& sources,
                                            const std::vector<Span>& allowed,
                                            const ParseLimits& limits, std::uint32_t* rejected);

// ---- Stage execution seam (the existing worker; a fake in tests) ---------------------------
struct StageRequest {
    TaskId task = 0;
    StageId stage = 0;
    Phase phase = Phase::Observe;
    core::TaskIntent intent = core::TaskIntent::Explain;   // trusted, set by the coordinator
    std::string system;                                   // trusted fixed instruction
    std::string user;                                     // bounded literal stage data
    std::uint32_t max_tokens = 0;
    std::uint64_t max_body_bytes = 0;
    std::uint64_t deadline_ms = 0;                        // absolute, same clock as the engine
};
class StageRunner {
public:
    virtual ~StageRunner() = default;
    // Runs ONE stage to completion (or cooperative cancellation) and returns its typed result.
    virtual core::GenerationResult run(const StageRequest& request, const std::atomic<bool>& cancel) = 0;
};

// ---- Parent task -------------------------------------------------------------------------
struct TaskBudget {
    std::uint32_t max_calls = 6;            // including rechecks and the one reserved synthesis
    std::uint32_t max_rechecks = 2;
    std::uint64_t max_prefill_tokens = 12288;
    std::uint64_t max_samples = 2048;
    std::uint64_t max_artifact_bytes = 128 * 1024;
    std::uint64_t max_answer_bytes = 64 * 1024;
    std::uint64_t deadline_ms = 180000;     // parent wall limit
    std::uint32_t observe_tokens = 256, recheck_tokens = 192, synthesis_tokens = 768;
    std::uint64_t observe_body_bytes = 2048;
    std::uint64_t synthesis_prompt_bytes = 3600;
};
struct Charge {
    std::uint32_t calls = 0, rechecks = 0;
    std::uint64_t prefill = 0, samples = 0;
};
// Monotonic parent ledger. One synthesis call and its token grant are reserved at plan time
// and cannot be spent by other phases. Freeing memory never replenishes calls or tokens.
class Ledger {
public:
    explicit Ledger(const TaskBudget& budget) : b_(budget) {}
    bool can_start(Phase phase, std::uint64_t prompt_bytes) const noexcept;
    std::uint32_t grant(Phase phase) const noexcept;
    // Charges a finished call: actual prompt tokens (estimate when unknown), actual sampled
    // tokens, or the full grant when a call was cancelled/failed without credible counters.
    // Returns false when reported counters exceed the grant (invariant failure).
    bool charge(Phase phase, std::uint64_t prompt_bytes, std::uint32_t granted,
                const core::GenerationResult& r) noexcept;
    const Charge& used() const noexcept { return used_; }
    bool synthesis_spent() const noexcept { return synthesis_spent_; }
private:
    TaskBudget b_;
    Charge used_;
    bool synthesis_spent_ = false;
};

enum class UnitState : std::uint8_t { Pending, Read, Partial, Failed, NotSelected, Budget, Deadline, Cancelled, Stale, Pressure };
const char* unit_state_name(UnitState) noexcept;
struct UnitReport {
    InputUnit unit;
    UnitState state = UnitState::Pending;
    std::string note;
};
struct StageReport {
    StageId id = 0;
    Phase phase = Phase::Observe;
    std::string target;            // e.g. "S1 L1-L40" or a review item
    core::GenerationResult result; // typed result (body kept only for synthesis)
    std::uint32_t accepted = 0, rejected = 0;
    Error store_error = Error::None;
};
struct ReviewItem {
    std::string description;       // deterministic text, built from exact spans
    std::vector<Span> spans;
    bool conflict = false;
    bool rechecked = false, resolved = false;
};
struct TaskRequest {
    std::string question;          // the operator's own text (trusted for intent and quotas)
    std::string model_identity;    // part of the artifact epoch
};
struct TaskResult {
    TaskId task = 0;
    core::TurnOutcome outcome = core::TurnOutcome::Failed;
    Scope scope = Scope::NotAttempted;
    Error error = Error::None;
    std::string answer;            // canonical answer bytes (synthesis body or evidence table)
    bool evidence_table = false;   // deterministic fallback, not a model answer
    std::vector<UnitReport> units;
    std::vector<StageReport> stages;
    std::vector<ReviewItem> review;
    std::vector<std::string> qualifications;
    std::vector<std::string> unverified_citations;
    std::uint32_t verified_citations = 0;
    std::uint32_t notes_given = 0, notes_omitted = 0;
    Charge used;
    std::uint64_t artifact_bytes = 0;
    std::uint64_t elapsed_ms = 0;
};
const char* task_outcome_label(const TaskResult& r) noexcept;
std::string describe_task(const TaskResult& r);

inline constexpr std::size_t kMaxQuestionBytes = 512;

struct TaskHooks {
    // Called before each stage for the sources it reads and before synthesis for all
    // sources: false means the original changed since admission (never re-read silently).
    std::function<bool(const SourceSnapshot&)> still_current;
    std::function<bool()> pressure;                    // true = do not start another stage
    std::function<void(const std::string&)> plan;      // one-line plan, once
    std::function<void(const StageReport&)> stage_done;
};

class Pipeline {
public:
    Pipeline(const SourceSet& sources, StageRunner& runner, const core::IMonoClock& clock,
             TaskBudget budget = {}, SegmentLimits segments = {});
    TaskResult run(const TaskRequest& request, const std::atomic<bool>& cancel, const TaskHooks& hooks = {});
private:
    const SourceSet& sources_;
    StageRunner& runner_;
    const core::IMonoClock& clock_;
    TaskBudget budget_;
    SegmentLimits segments_;
};

// Exposed for tests: the trusted fixed stage instructions and data rendering.
std::string_view stage_system(Phase phase) noexcept;
std::string render_lines(const SourceSnapshot& s, const Span& span, std::string_view prefix);
std::string span_label(const SourceSet& sources, const Span& span);

} // namespace nanshe::bicp
#endif

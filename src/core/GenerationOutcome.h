#ifndef SALIX_NANSHE_GENERATION_OUTCOME_H
#define SALIX_NANSHE_GENERATION_OUTCOME_H
// Adaptive inference (DOT NANSHE-ADAPTIVE-DOT-DESIGN-M01 _002, Claudia checkpoint 01):
// typed, truthful generation results. Separates WHY the backend stopped (StopReason) from
// WHAT the answer is (TurnOutcome) and whether its structure was checked (StructureCheck).
// Numeric values follow the proposed NSH2 v2 Final encoding (Completion contract).
// Portable C++17; no model, OS, transport or network code.
#include <core/InferenceFailure.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace nanshe::core {

enum class StopReason : std::uint8_t {
    None = 0,             // not yet stopped (never valid in a final result)
    ModelEog = 1,         // backend sampled an end-of-generation token
    ConfiguredStop = 2,   // trusted configured stop sequence matched
    StepBudget = 3,       // INTERNAL slice cap; never legal in a final result
    TotalTokens = 4,      // turn token budget exhausted
    Context = 5,          // model context window exhausted
    OutputBytes = 6,      // canonical body byte ceiling reached
    Deadline = 7,         // absolute turn deadline passed
    Cancelled = 8,        // worker observed cancellation
    ResourcePressure = 9, // governor withdrew the lease
    DecodeError = 10,     // backend decode/sample failure
    InvalidOutput = 11,   // invalid UTF-8 / unsupported token output
    UnknownLegacy = 12,   // produced by a legacy path that cannot prove a stop
    AdmissionRefused = 13 // no decode admitted (see diagnostic/failure for why)
};
enum class TurnOutcome : std::uint8_t { Completed = 1, Partial = 2, Refused = 3, Failed = 4, Cancelled = 5 };
enum class StructureCheck : std::uint8_t { NotApplicable = 1, NotRun = 2, Passed = 3, Incomplete = 4, Invalid = 5 };
enum class BackendKind : std::uint8_t { Cpu = 1, VerifiedCuda = 2, Unverified = 3, Mock = 4 };
enum class DiagnosticCode : std::uint8_t {
    None = 0, EmptyOutput = 1, BadInput = 2, Busy = 3, UnsupportedProfile = 4,
    ResourceUnknown = 5, ModelDoesNotFit = 6, UnsafeLiteral = 7, StorageUnavailable = 8
};
enum class TaskIntent : std::uint8_t { QuickChat = 0, Explain = 1, Code = 2, Analysis = 3, Research = 4 };

struct GenerationCounters {
    std::uint32_t prompt_tokens = 0;     // actual tokenized prefill
    std::uint32_t sampled = 0;           // successful sampling calls, including EOG
    std::uint32_t accepted = 0;          // non-terminal tokens accepted into generation
    std::uint32_t emitted = 0;           // accepted tokens whose bytes reached the body
    std::uint32_t context_tokens = 0;    // runtime context capacity
    std::uint32_t slices = 0;            // generation slices run (1 + continuations)
    std::uint64_t body_bytes = 0;        // canonical UTF-8 body size
    std::uint32_t dropped_incomplete_bytes = 0;  // torn UTF-8 suffix withheld at the stop
    // Engine-local observations. Never serialized into the Profile 1 final.
    std::uint32_t evaluated_input = 0; // successful full prefill batches only
    std::uint32_t refused_input = 0;   // tokenized but refused by the planner
    bool uncertain_batch = false;
};
struct GenerationTimings {
    std::uint64_t prefill_ms = 0, first_token_ms = 0, decode_ms = 0, total_ms = 0;
};
struct GenerationResult {
    TurnOutcome outcome = TurnOutcome::Failed;
    StopReason stop = StopReason::UnknownLegacy;
    StructureCheck check = StructureCheck::NotRun;
    BackendKind backend = BackendKind::Unverified;
    DiagnosticCode diagnostic = DiagnosticCode::None;
    InferenceFailureCode failure = InferenceFailureCode::None;  // legacy category
    TaskIntent intent = TaskIntent::QuickChat;
    GenerationCounters counters;
    GenerationTimings timings;
    std::string body;                    // exact canonical UTF-8 (empty unless Completed/Partial/Cancelled prefix)
    // Why a possible same-turn continuation did not run (None when not applicable).
    StopReason continuation_declined = StopReason::None;
    // Conversation bookkeeping (filled by the conversation owner, not the backend).
    bool history_committed = false;
    bool history_excerpted = false;      // replay holds a bounded excerpt, not the full body
    std::uint64_t history_bytes = 0;
    std::string plan;                    // describe_plan() of the admitted plan (numbers only)
    std::uint32_t context_pairs_omitted = 0;   // older complete pairs left out of THIS prompt for output room
    std::string replay_text;             // exact bytes committed to replay history (empty if none);
                                         // checkpoint mirrors must store THIS, not the full body
};

const char* stop_reason_name(StopReason s) noexcept;
const char* outcome_name(TurnOutcome o) noexcept;
const char* structure_check_name(StructureCheck c) noexcept;
const char* backend_kind_name(BackendKind b) noexcept;
const char* diagnostic_name(DiagnosticCode d) noexcept;
const char* intent_name(TaskIntent i) noexcept;

// Strict UTF-8 (no overlongs/surrogates). `complete_utf8_prefix` returns the length of the
// longest prefix made of complete valid code points; `invalid` is set when the bytes after
// that prefix can never become valid (as opposed to a merely incomplete trailing sequence).
bool valid_utf8(std::string_view text) noexcept;
std::size_t complete_utf8_prefix(std::string_view text, bool& invalid) noexcept;
std::size_t utf8_floor(std::string_view text, std::size_t max_bytes) noexcept;

// Lightweight lexical structure assessment. Passed means "fences and brackets/strings are
// lexically balanced", never "compiles" or "correct".
StructureCheck assess_structure(std::string_view body, TaskIntent intent) noexcept;

// Telemetry (D-B02-5 P2): how many fenced blocks the lexical check above could look at. Same
// fence-line rule, tag normalisation and lexer allowlist as assess_structure; counts only, it
// never changes a check or an outcome. A closed block is `checked` when a lexer applies,
// otherwise `unchecked` (`unlabelled` is the subset of unchecked blocks with no tag). A block
// still open at the end counts as `unclosed` only. Counters saturate at UINT32_MAX. Lexical
// coverage is not semantic correctness.
struct FenceCoverage { std::uint32_t checked = 0, unchecked = 0, unlabelled = 0, unclosed = 0; };
FenceCoverage fence_coverage(std::string_view body) noexcept;

// Outcome for a final stop. StepBudget must be mapped by the caller before calling.
TurnOutcome classify_outcome(StopReason final_stop, bool has_body, StructureCheck check) noexcept;

// Contract invariants for a FINAL result (Completion contract section "Separate four facts").
bool result_invariants_hold(const GenerationResult& r, std::string* why = nullptr);

// Deterministic bounded replay projection of an assistant body for future model context.
// Full bodies are delivered separately; this only bounds what the next turn replays.
// Returns an empty string when nothing safe can be projected.
std::string replay_projection(std::string_view body, bool incomplete, std::size_t max_bytes,
                              bool& excerpted);

// One-line, privacy-safe diagnostic summary (no body text).
std::string describe_result(const GenerationResult& r);
// Plain-language reason a delivered answer is NOT a completed answer (empty for Completed).
// Shared by every user-facing path (CLI, chat-tools, pipe logs) so they label identically.
std::string operator_outcome_note(const GenerationResult& r);
// Informational line when older exchanges were left out of the prompt for output room.
std::string context_note(const GenerationResult& r);
// Machine-stable status token for transcript markers (e.g. chat-tools CHAT_RESULT):
// "completed", "partial stop=<stop>", "cancelled", "failed stop=<stop>", "refused".
std::string result_status_token(const GenerationResult& r);

} // namespace nanshe::core
#endif

#ifndef SALIX_NANSHE_INFERENCE_PLANNER_H
#define SALIX_NANSHE_INFERENCE_PLANNER_H
// Adaptive checkpoint 03: deterministic, model-free per-turn planning (DOT _002 "Planning and
// lifecycle"). The classifier reads ONLY the operator's own text (or a trusted tool hint):
// retrieved/source text can never raise the class or budget. Grants are DOT's candidate
// starting values, unvalidated; policy ceilings always bind. The plan is immutable once made.
#include <core/GenerationOutcome.h>
#include <core/GenerationTurn.h>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace nanshe::core {

struct IntentGrant {
    std::uint32_t first_tokens;
    std::uint32_t total_tokens;
    std::uint64_t deadline_ms;   // relative maximum for the whole turn
};
// DOT candidate table: QuickChat 64/128/30 s, Explain 128/384/90 s, Code 256/768/180 s,
// Analysis 192/640/180 s, Research 192/512/180 s.
IntentGrant candidate_grant(TaskIntent intent) noexcept;

struct PlannerPolicy {
    std::uint32_t context_ceiling = 2048;     // policy context ceiling (tokens)
    std::uint32_t guard_tokens = 16;          // template/stop overhead reserve (candidate floor)
    std::uint32_t max_total_tokens = 1024;    // hard per-turn ceiling across classes
    std::uint32_t max_continuations = 2;      // same-turn slices after the first
    std::uint64_t max_body_bytes = 65536;     // service hard byte ceiling
    std::uint64_t hard_deadline_ms = 180000;  // service hard wall ceiling per turn
};

struct PlanInput {
    TaskIntent intent = TaskIntent::QuickChat;
    std::uint32_t input_tokens = 0;           // ACTUAL formatted prompt tokens (backend tokenizer)
    std::uint32_t runtime_context = 0;        // llama_n_ctx of the loaded context
    std::uint32_t supported_context = 0;      // model training context (0 = unknown -> runtime)
    std::uint64_t now_ms = 0;                 // IMonoClock
    std::uint64_t client_max_body_bytes = 0;  // 0 = no client limit
    std::uint64_t client_deadline_ms = 0;     // absolute, 0 = none
    std::uint32_t resource_token_ceiling = 0; // governor ceiling, 0 = none
};

struct TurnPlan {
    bool admitted = false;
    DiagnosticCode diagnostic = DiagnosticCode::None;
    InferenceFailureCode failure = InferenceFailureCode::None;
    TaskIntent intent = TaskIntent::QuickChat;
    std::uint32_t input_tokens = 0, context_tokens = 0, guard_tokens = 0, available_tokens = 0;
    std::uint32_t first_tokens = 0, step_tokens = 0, total_tokens = 0, max_continuations = 0;
    std::uint64_t max_body_bytes = 0, deadline_ms = 0;
    bool legacy = false;   // fixed historical budget: intent is reported, never used for sizing
    ContinuationPlan continuation() const noexcept { return {first_tokens, step_tokens, max_continuations}; }
    TurnLimits limits() const noexcept { return {total_tokens, max_body_bytes, deadline_ms}; }
};

TurnPlan plan_turn(const PlanInput& in, const PlannerPolicy& policy) noexcept;
// Exact legacy semantics (128 tokens, refuse when prompt + 128 >= context, no continuation),
// used by legacy IEngine callers so their behaviour does not change silently.
TurnPlan legacy_plan(std::uint32_t input_tokens, std::uint32_t runtime_context, std::uint64_t max_body_bytes) noexcept;

// Cheap deterministic classifier over the operator's own text. A trusted hint wins.
TaskIntent classify_intent(std::string_view user_text, std::optional<TaskIntent> trusted_hint = std::nullopt);

std::string describe_plan(const TurnPlan& p);

} // namespace nanshe::core
#endif

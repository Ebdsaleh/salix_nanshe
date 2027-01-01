#pragma once

#include <core/InferencePlanner.h>
#include <algorithm>
#include <cstdint>
#include <limits>

namespace nanshe::engine::llama::detail {

inline std::uint64_t after_ms(std::uint64_t start, std::uint64_t duration) noexcept {
    return start + std::min(duration, (std::numeric_limits<std::uint64_t>::max)() - start);
}

inline constexpr std::uint32_t MaxLongOutput = 8192;
inline constexpr std::uint32_t MaxLongContext = 16384;
inline constexpr std::uint64_t MaxTurnMs = 3600000;

// Larger KV allocations require a supervised, pre-reserved window. Avoid
// rounding an odd request beyond the reservation or extrapolating RoPE.
inline bool valid_window(std::uint32_t requested, std::int64_t trained) noexcept {
    return requested >= 256 && requested <= MaxLongContext &&
           (requested <= 2048 || (requested % 256 == 0 && trained >= requested));
}

inline std::uint64_t decode_budget(core::TaskIntent intent, std::uint32_t total,
                                   core::BackendKind backend) noexcept {
    const auto grant = core::candidate_grant(intent);
    if (total <= grant.total_tokens) return grant.deadline_ms;
    // ERIDU 5f8024: ~134 ms/output including prefill on partial offload.
    // CPU baseline ~250 ms/output. These are allowances, never speed claims.
    const std::uint64_t per_token = backend == core::BackendKind::Cpu ? 300 : 180;
    return std::max(grant.deadline_ms, per_token * total);
}

// Trusted resident settings only. Zero selects automatic. The request is
// an upper bound independent of the governor's (possibly tighter) ceiling.
// Unverified is the actual CUDA state before this turn proves placement.
inline core::TurnPlan long_form_plan(const core::PlanInput& in, const core::PlannerPolicy& policy,
                                     core::BackendKind backend, std::uint32_t requested) noexcept {
    auto p = core::plan_turn(in, policy);
    if (!p.admitted) return p;
    if (requested > MaxLongOutput || !in.client_deadline_ms || !policy.hard_deadline_ms ||
        !p.max_body_bytes || p.context_tokens > MaxLongContext ||
        (p.context_tokens > 2048 && !in.supported_context) ||
        (backend != core::BackendKind::Cpu && backend != core::BackendKind::Unverified &&
         backend != core::BackendKind::VerifiedCuda)) {
        core::TurnPlan denied;
        denied.input_tokens = in.input_tokens;
        denied.intent = in.intent;
        denied.failure = core::InferenceFailureCode::InvalidInput;
        denied.diagnostic = core::DiagnosticCode::BadInput;
        return denied;
    }

    // Keep the small-window chat default. Give explanatory and structured
    // answers the same room as code. Actual formatted history always wins.
    const auto floor = in.intent == core::TaskIntent::QuickChat ? 1024u : 1536u;
    const auto target = requested ? requested : std::max(floor, p.context_tokens / 2);
    p.total_tokens = std::min({target, MaxLongOutput, p.available_tokens, policy.max_total_tokens});
    if (in.resource_token_ceiling)
        p.total_tokens = std::min(p.total_tokens, in.resource_token_ceiling);
    p.max_body_bytes = std::min<std::uint64_t>(p.max_body_bytes, 65536);

    // Equal slices preserve repeated-slice detection. A short final slice
    // is bounded by the global counter. No new sampler, KV or clock per slice.
    const auto extra = std::min(15u, policy.max_continuations);
    const auto minimum = (p.total_tokens + extra) / (1 + extra);
    const auto normal = in.intent == core::TaskIntent::QuickChat ? 384u : 512u;
    p.first_tokens = p.step_tokens = std::min(p.total_tokens, std::max(normal, minimum));
    p.max_continuations = (p.total_tokens - 1) / p.step_tokens;

    const auto prefill = (backend == core::BackendKind::Cpu ? 180ULL : 10ULL) * in.input_tokens;
    const auto wall = std::min<std::uint64_t>(prefill + decode_budget(in.intent, p.total_tokens, backend),
                                              std::min(policy.hard_deadline_ms, MaxTurnMs));
    p.deadline_ms = std::min(in.client_deadline_ms, after_ms(in.now_ms, wall));
    return p;
}

// Only the governed resident automatic path opts in implicitly. Other
// callers retain the original intent and CPU phase policy.
inline core::TurnPlan stage_plan(const core::PlanInput& input, const core::PlannerPolicy& policy,
                                 core::BackendKind backend, bool governed) noexcept {
    if (input.resident_automatic && governed && input.client_deadline_ms)
        return long_form_plan(input, policy, backend, 0);
    auto plan = core::plan_turn(input, policy);
    if (!plan.admitted || input.intent != core::TaskIntent::QuickChat ||
        backend != core::BackendKind::Cpu || !governed || !input.client_deadline_ms ||
        plan.deadline_ms <= input.now_ms) return plan;

    // ERIDU a9b0b7: 60041 ms for 425 confirmed tokens (~142 ms/token).
    // Round up with ~25% headroom for variability. This is a maximum credit,
    // not a delay. The decode phase cannot spend unused prompt credit.
    constexpr std::uint64_t max_ms_per_input = 180;
    const auto credit = max_ms_per_input * input.input_tokens;
    plan.deadline_ms = std::min({input.client_deadline_ms,
                                after_ms(input.now_ms, policy.hard_deadline_ms),
                                after_ms(plan.deadline_ms, credit)});
    return plan;
}

inline core::TurnLimits decode_limits(const core::TurnPlan& plan, std::uint64_t prefill_done) noexcept {
    auto limits = plan.limits();
    if (plan.intent == core::TaskIntent::QuickChat && !plan.legacy && limits.deadline_ms) {
        const auto grant = decode_budget(plan.intent, plan.total_tokens, core::BackendKind::Cpu);
        limits.deadline_ms = std::min(limits.deadline_ms, after_ms(prefill_done, grant));
    }
    return limits;
}

} // namespace nanshe::engine::llama::detail

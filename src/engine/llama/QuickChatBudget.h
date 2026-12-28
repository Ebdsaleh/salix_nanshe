#pragma once

#include <core/InferencePlanner.h>
#include <algorithm>
#include <cstdint>
#include <limits>

namespace nanshe::engine::llama::detail {

inline std::uint64_t after_ms(std::uint64_t start, std::uint64_t duration) noexcept {
    return start + std::min(duration, (std::numeric_limits<std::uint64_t>::max)() - start);
}

// The planner has the absolute caller cap only here. Never infer it from a
// deadline already clipped to the intent grant. Only a governed CPU stage
// with a known outer cap may budget prompt evaluation separately.
inline core::TurnPlan stage_plan(const core::PlanInput& input, const core::PlannerPolicy& policy,
                                 core::BackendKind backend, bool governed) noexcept {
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
        const auto grant = core::candidate_grant(plan.intent);
        limits.deadline_ms = std::min(limits.deadline_ms, after_ms(prefill_done, grant.deadline_ms));
    }
    return limits;
}

} // namespace nanshe::engine::llama::detail

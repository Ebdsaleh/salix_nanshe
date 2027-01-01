#include <bicp/WorkerStageRunner.h>
#include <chrono>

namespace nanshe::bicp {

core::GenerationResult WorkerStageRunner::run(const StageRequest& request, const std::atomic<bool>& cancel) {
    using core::TurnOutcome;
    core::InferenceWorker::SubmitOptions o;
    o.adaptive = true;
    o.intent = request.intent;
    o.client_max_body_bytes = request.max_body_bytes;
    o.client_deadline_ms = request.deadline_ms;
    o.pressure = pressure_;
    o.token_ceiling = request.max_tokens;
    core::GenerationResult refused;
    refused.outcome = TurnOutcome::Refused;
    refused.stop = core::StopReason::AdmissionRefused;
    refused.failure = core::InferenceFailureCode::InvalidInput;
    refused.intent = request.intent;
    if (cancel.load()) {
        refused.outcome = TurnOutcome::Cancelled;
        refused.stop = core::StopReason::Cancelled;
        return refused;
    }
    const auto ticket = worker_.submit_stage(request.system, request.user, o);
    if (ticket.status != core::InferenceDispatchQueue::SubmitStatus::Accepted) return refused;
    bool asked = false;
    while (ticket.result.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
        if (cancel.load() && !asked) {
            // One request-scoped call covers queued, starting and running: it cannot reach
            // another stage's job (the old pending-then-active pair could miss the handover).
            const auto r = worker_.cancel(ticket);
            asked = r != core::InferenceWorker::CancelResult::UnknownRequest &&
                    r != core::InferenceWorker::CancelResult::WrongInstance;
        }
    }
    const auto done = ticket.result.get();
    if (done.has_typed) return done.typed;
    core::GenerationResult r;
    r.intent = request.intent;
    if (done.code == core::InferenceWorker::ResultCode::Cancelled) {
        r.outcome = TurnOutcome::Cancelled;
        r.stop = core::StopReason::Cancelled;
    } else {
        r.outcome = TurnOutcome::Failed;
        r.stop = core::StopReason::DecodeError;
        r.failure = done.failure;
    }
    return r;
}

} // namespace nanshe::bicp

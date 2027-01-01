#include <cli/ResearchTurn.h>
#include <chrono>
#include <ostream>
namespace nanshe::cli {
namespace {
research::ModelReply stage_call(const ResearchTurnContext& ctx, const std::string& system, const std::string& user,
                                const std::atomic<bool>& cancel, std::uint32_t max_tokens) {
    using core::TurnOutcome;
    research::ModelReply reply;
    if (cancel.load()) { reply.cancelled = true; return reply; }
    core::InferenceWorker::SubmitOptions opt;
    opt.adaptive = true;
    opt.intent = core::TaskIntent::Research;
    opt.client_max_body_bytes = 16384;
    opt.pressure = ctx.pressure;
    opt.token_ceiling = max_tokens;
    const auto ticket = ctx.worker->submit_stage(system, user, opt);
    if (ticket.status != core::InferenceDispatchQueue::SubmitStatus::Accepted) { reply.note = "worker busy"; return reply; }
    bool asked = false;
    while (ticket.result.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
        if (cancel.load() && !asked) {
            const auto r = ctx.worker->cancel(ticket);
            asked = r != core::InferenceWorker::CancelResult::UnknownRequest &&
                    r != core::InferenceWorker::CancelResult::WrongInstance;
        }
    }
    const auto done = ticket.result.get();
    if (!done.has_typed) {
        reply.cancelled = done.code == core::InferenceWorker::ResultCode::Cancelled;
        reply.note = "no typed result";
        return reply;
    }
    const auto& r = done.typed;
    reply.cancelled = r.outcome == TurnOutcome::Cancelled;
    reply.ok = !r.body.empty() && (r.outcome == TurnOutcome::Completed || r.outcome == TurnOutcome::Partial);
    reply.text = r.body;
    if (r.outcome == TurnOutcome::Partial) reply.note = "PARTIAL ANSWER: " + std::string(core::operator_outcome_note(r)) + ".";
    else if (!reply.ok) reply.note = std::string(core::outcome_name(r.outcome)) + " / " + core::stop_reason_name(r.stop);
    return reply;
}
} // namespace

bool try_research_turn(const ResearchTurnContext& ctx, const std::string& question,
                       const std::atomic<bool>& cancel, research::AutoResult& result, std::string& reason) {
    auto route = research::route_question(question);
    if (!route.research && route.ambiguous && ctx.model_route && ctx.worker && ctx.online && question.size() <= 400) {
        const auto reply = stage_call(ctx, research::kRouteSystem, question, cancel, 4);
        if (reply.ok && research::parse_model_route(reply.text)) {
            route.research = true;
            route.reason = "the local model judged that it needs a web search";
        }
    }
    reason = route.reason;
    if (!route.research) return false;
    std::ostream& out = *ctx.out;
    out << "[Nanshe] research: " << route.reason << "\n" << std::flush;
    research::ModelFn model;
    if (ctx.worker)
        model = [&](const std::string& system, const std::string& user) { return stage_call(ctx, system, user, cancel, 0); };
    result = research::run_auto_research(*ctx.session, question, ctx.online, model, cancel,
                                         [&](const std::string& s) { out << "[Nanshe] " << s << "\n" << std::flush; });
    out << research::render_auto_result(result);
    // One exchange enters the conversation so follow-ups can refer to it. Never source text.
    if (ctx.worker && result.status == research::AutoStatus::Answered) {
        std::string user = question;
        user.resize(core::utf8_floor(user, 1024));
        const auto t = ctx.worker->submit_record(user, result.answer, !result.model_note.empty());
        if (t.status == core::InferenceDispatchQueue::SubmitStatus::Accepted) (void)t.result.get();
    }
    return true;
}
} // namespace nanshe::cli

#include <engine/llama/QuickChatBudget.h>
#include <engine/llama/GraniteConversationEngine.h>
#include <algorithm>
#include <engine/llama/Granite33TextChat.h>
#include <core/InferenceFailure.h>
#include <stdexcept>
#include <iostream>
#include <utility>

namespace nanshe::engine::llama {

GraniteConversationEngine::GraniteConversationEngine(
    ConversationModelProfile profile, GpuOffloadPolicy offload)
    : profile_(profile),
      history_(nanshe::core::ConversationHistory::Limits{4, 1024, 4096}) {
    if (!model_.set_gpu_offload_policy(offload))
        throw std::invalid_argument("Invalid GPU offload policy");
}
std::string GraniteConversationEngine::backend_diagnostics() const {
    return model_.backend_diagnostics();
}

bool GraniteConversationEngine::load_model_asset(const std::string& path) {
    history_.clear();
    return model_.load_model_asset(path);
}

void GraniteConversationEngine::unload_model_asset() {
    history_.clear();
    model_.unload_model_asset();
}

nanshe::core::GenerationResult GraniteConversationEngine::generate(
    const std::string& input, const ConversationTurnOptions& options) {
    using namespace nanshe::core;
    // Preserve even oldest pairs that append_user might otherwise evict
    // if actual generation fails or the reply cannot be stored.
    auto before = history_;
    if (!history_.append_user(input)) {
        GenerationResult r;
        r.outcome = TurnOutcome::Refused;
        r.stop = StopReason::AdmissionRefused;
        r.failure = InferenceFailureCode::InvalidInput;
        r.diagnostic = DiagnosticCode::BadInput;
        r.intent = options.intent;
        return r;
    }
    std::string plan_text;
    TypedTurnRequest request;
    request.intent = options.intent;
    request.cancel = options.cancel;
    request.pressure = options.pressure;
    request.preview = options.preview;
    // Adaptive: prefer leaving older exchanges out of this prompt over starving the answer
    // (e.g. a complete C++ program) of output room. Legacy keeps the first admitted window.
    if (options.adaptive)
        request.desired_output_tokens = output_reserve(options.intent, options.policy);
    const SteadyMonoClock clock;
    if (options.adaptive) {
        request.planner = [&options, &clock, &plan_text](std::uint32_t prompt, std::uint32_t runtime, std::uint32_t train) {
            PlanInput in;
            in.intent = options.intent;
            in.input_tokens = prompt;
            in.runtime_context = runtime;
            in.supported_context = train;
            in.now_ms = clock.now_ms();
            in.client_max_body_bytes = options.client_max_body_bytes;
            in.client_deadline_ms = options.client_deadline_ms;
            in.resource_token_ceiling = options.resource_token_ceiling;
            const TurnPlan p = plan_turn(in, options.policy);
            if (p.admitted) plan_text = describe_plan(p);
            return p;
        };
    } else {
        const TaskIntent turn_intent = options.intent;
        request.planner = [&plan_text, turn_intent](std::uint32_t prompt, std::uint32_t runtime, std::uint32_t) {
            TurnPlan p = legacy_plan(prompt, runtime, 65536);
            p.intent = turn_intent;   // reported so plan and status agree; the budget stays 128
            if (p.admitted) plan_text = describe_plan(p);
            return p;
        };
    }
    EngineTurn turn = profile_ == ConversationModelProfile::Qwen4
        ? model_.generate_qwen4_history(history_.snapshot(), request)
        : model_.generate_granite_history(history_.snapshot(), request);
    GenerationResult r = std::move(turn.result);
    if (r.plan.empty()) r.plan = plan_text;   // the engine reports the plan of the chosen window
    if (options.plan_description) *options.plan_description = r.plan;
    // Only token counts/latency: never persist prompts, model replies,
    // local path contents or retrieved evidence in backend metrics.
    if (r.counters.sampled > 0)
        std::cerr << "[Nanshe] generation " << model_.last_generation_metrics() << '\n';
    // Literal safety applies to the delivered body too: model output is data and must not
    // carry control-token prefixes back into a future prompt.
    if (!r.body.empty() && !chat::safe_literal_text(r.body)) {
        r.body.clear();
        r.counters.body_bytes = 0;
        r.outcome = TurnOutcome::Failed;
        r.stop = StopReason::InvalidOutput;
        r.diagnostic = DiagnosticCode::UnsafeLiteral;
        r.failure = InferenceFailureCode::UnsafeOutput;
    }
    const bool deliverable = r.outcome == TurnOutcome::Completed || r.outcome == TurnOutcome::Partial;
    if (deliverable) {
        bool excerpted = false;
        const std::string projection = replay_projection(r.body, r.outcome == TurnOutcome::Partial, 1024, excerpted);
        if (!projection.empty() && chat::safe_literal_text(projection) && history_.append_assistant(projection)) {
            r.history_committed = true;
            r.history_excerpted = excerpted;
            r.history_bytes = projection.size();
            r.replay_text = projection;
            return r;
        }
    }
    // Cancelled / Failed / Refused (or an unprojectable body): the turn is not replayed.
    history_ = std::move(before);
    r.history_committed = false;
    return r;
}

std::string GraniteConversationEngine::predict_next_sequence(
    const std::string& input) {
    using Error = nanshe::core::InferenceFailure;
    using Code = nanshe::core::InferenceFailureCode;
    using nanshe::core::TurnOutcome;
    // Legacy IEngine contract: historical 128-token budget, no continuation. A body longer
    // than the 1,024-byte replay limit is now DELIVERED (history keeps a marked excerpt)
    // instead of being discarded with OutputTooLarge.
    const auto r = generate(input, ConversationTurnOptions{});
    if (r.outcome == TurnOutcome::Completed || r.outcome == TurnOutcome::Partial) return r.body;
    if (r.outcome == TurnOutcome::Cancelled) throw Error(Code::BackendError);
    throw Error(r.failure == Code::None ? Code::BackendError : r.failure);
}

nanshe::core::GenerationResult GraniteConversationEngine::generate_turn(
    std::string_view prompt, const nanshe::core::TypedTurnOptions& typed) {
    ConversationTurnOptions options;
    options.adaptive = typed.adaptive;
    options.intent = typed.intent;
    options.client_max_body_bytes = typed.client_max_body_bytes;
    options.client_deadline_ms = typed.client_deadline_ms;
    options.cancel = typed.cancel;
    options.pressure = typed.pressure;
    options.preview = typed.preview;
    return generate(std::string(prompt), options);
}


nanshe::core::GenerationResult GraniteConversationEngine::generate_stage(
    std::string_view system, std::string_view user, const nanshe::core::TypedTurnOptions& typed) {
    using namespace nanshe::core;
    std::string plan_text;
    TypedTurnRequest request;
    request.intent = typed.intent;
    request.cancel = typed.cancel;
    request.pressure = typed.pressure;
    request.preview = typed.preview;
    const SteadyMonoClock clock;
    PlannerPolicy policy{};
    auto *budget = typed.resident_budget;
    if (budget) {
        policy.context_ceiling = budget->context;
        policy.max_total_tokens = detail::MaxLongOutput;
        policy.max_continuations = 15;
        policy.hard_deadline_ms = budget->wall_ms;
    }
    request.planner = [&](std::uint32_t prompt, std::uint32_t runtime, std::uint32_t train) {
        PlanInput in;
        in.intent = typed.intent;
        in.input_tokens = prompt;
        in.runtime_context = runtime;
        in.supported_context = train;
        in.now_ms = clock.now_ms();
        in.client_max_body_bytes = typed.client_max_body_bytes;
        in.client_deadline_ms = typed.client_deadline_ms;
        in.resource_token_ceiling = typed.max_total_tokens;
        in.resident_automatic = typed.resident_automatic;
        const bool governed = typed.pressure && *typed.pressure;
        const TurnPlan p = budget && governed
            ? detail::long_form_plan(in, policy, model_.backend_kind(), budget->output)
            : detail::stage_plan(in, policy, model_.backend_kind(), governed);
        if (budget) {
            budget->effective = p.total_tokens;
            budget->available = p.available_tokens;
            budget->slice = p.step_tokens;
            budget->deadline_ms = p.deadline_ms;
            budget->planned_ms = p.deadline_ms > in.now_ms ? p.deadline_ms - in.now_ms : 0;
        }
        if (p.admitted) plan_text = describe_plan(p);
        return p;
    };
    EngineTurn turn = model_.generate_stage(system, user, request, profile_ == ConversationModelProfile::Qwen4);
    GenerationResult r = std::move(turn.result);
    if (r.plan.empty()) r.plan = plan_text;
    if (r.counters.sampled > 0)
        std::cerr << "[Nanshe] stage generation " << model_.last_generation_metrics() << '\n';
    if (!r.body.empty() && !chat::safe_literal_text(r.body)) {
        r.body.clear();
        r.counters.body_bytes = 0;
        r.outcome = TurnOutcome::Failed;
        r.stop = StopReason::InvalidOutput;
        r.diagnostic = DiagnosticCode::UnsafeLiteral;
        r.failure = InferenceFailureCode::UnsafeOutput;
    }
    r.history_committed = false;   // stage text never enters the user conversation
    r.history_excerpted = false;
    r.replay_text.clear();
    return r;
}

bool GraniteConversationEngine::record_turn(std::string_view user, std::string_view assistant, bool partial) {
    using namespace nanshe::core;
    if (!chat::safe_literal_text(user) || !chat::safe_literal_text(assistant)) return false;
    bool excerpted = false;
    const std::string projection = replay_projection(assistant, partial, 1024, excerpted);
    if (projection.empty() || !chat::safe_literal_text(projection)) return false;
    auto before = history_;
    if (history_.append_user(user) && history_.append_assistant(projection)) return true;
    history_ = std::move(before);
    return false;
}

bool GraniteConversationEngine::restore_conversation(
    const nanshe::core::ConversationHistory& source) {
    if(source.has_pending_user() || source.complete_pairs()>4 ||
       source.bytes_in_use()>4096) return false;
    const auto entries=source.snapshot();
    if(entries.size()%2!=0 || entries.size()>8)return false;
    nanshe::core::ConversationHistory checked({4,1024,4096});
    for(std::size_t i=0;i<entries.size();i+=2) {
        if(entries[i].role!=nanshe::core::ConversationHistory::Role::User ||
           entries[i+1].role!=nanshe::core::ConversationHistory::Role::Assistant ||
           !checked.append_user(entries[i].text) ||
           !checked.append_assistant(entries[i+1].text))return false;
    }
    if(checked.complete_pairs()!=entries.size()/2)return false;
    history_=std::move(checked);
    model_.clear_compute_state();
    return true;
}

std::size_t GraniteConversationEngine::get_memory_footprint() const {
    return model_.get_memory_footprint();
}

void GraniteConversationEngine::clear_compute_state() {
    // Context/KV reset does not erase semantic conversation history.
    model_.clear_compute_state();
}

} // namespace nanshe::engine::llama

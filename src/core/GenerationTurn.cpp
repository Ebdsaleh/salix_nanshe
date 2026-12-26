#include <core/GenerationTurn.h>
#include <chrono>

namespace nanshe::core {

std::uint64_t SteadyMonoClock::now_ms() const {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

GenerationTurn::GenerationTurn(ITokenBackend& backend, const IMonoClock& clock, std::uint32_t prompt_tokens,
                               std::uint32_t context_capacity, TurnLimits limits)
    : backend_(backend), clock_(clock), limits_(limits), position_(prompt_tokens) {
    counters_.prompt_tokens = prompt_tokens;
    counters_.context_tokens = context_capacity;
    start_ms_ = clock_.now_ms();
}

bool GenerationTurn::commit(StopReason& stop) {
    bool invalid = false;
    const std::size_t ok = complete_utf8_prefix(staging_, invalid);
    if (invalid) { stop = StopReason::InvalidOutput; return false; }
    if (ok == 0) return true;
    const std::uint64_t room = limits_.max_body_bytes > body_.size() ? limits_.max_body_bytes - body_.size() : 0;
    std::size_t take = ok;
    bool capped = false;
    if (take > room) {
        take = utf8_floor(std::string_view(staging_).substr(0, ok), static_cast<std::size_t>(room));
        capped = true;
    }
    body_.append(staging_, 0, take);
    current_slice_.append(staging_, 0, take);
    // Provisional, complete UTF-8 only. Never a terminal result or a receipt.
    if (take && preview_ && *preview_) (*preview_)(body_);
    last_slice_bytes_ += take;
    std::size_t done = 0;
    while (done < staged_ends_.size() && staged_ends_[done] <= take) ++done;
    counters_.emitted += static_cast<std::uint32_t>(done);
    staged_ends_.erase(staged_ends_.begin(), staged_ends_.begin() + static_cast<std::ptrdiff_t>(done));
    for (auto& e : staged_ends_) e -= take;
    staging_.erase(0, take);
    counters_.body_bytes = body_.size();
    if (capped) { stop = StopReason::OutputBytes; return false; }
    return true;
}

StopReason GenerationTurn::advance(std::uint32_t slice_tokens, const std::atomic<bool>* cancel,
                                   const std::function<bool()>* pressure) {
    last_slice_bytes_ = 0;
    current_slice_.clear();
    ++counters_.slices;
    std::uint32_t in_slice = 0;
    auto stop = [&](StopReason s) {
        last_stop_ = s;
        if (s == StopReason::StepBudget) {
            repeated_ = !current_slice_.empty() && current_slice_ == previous_slice_;
            previous_slice_ = current_slice_;
        }
        return s;
    };
    if (broken_) return stop(StopReason::DecodeError);
    for (;;) {
        if (cancel && cancel->load()) return stop(StopReason::Cancelled);
        if (limits_.deadline_ms != 0 && clock_.now_ms() >= limits_.deadline_ms) return stop(StopReason::Deadline);
        if (pressure && *pressure && (*pressure)()) return stop(StopReason::ResourcePressure);
        if (counters_.accepted >= limits_.total_tokens) return stop(StopReason::TotalTokens);
        if (in_slice >= slice_tokens) return stop(StopReason::StepBudget);
        if (position_ >= counters_.context_tokens) { broken_ = true; return stop(StopReason::Context); }
        if (pending_) {
            if (!backend_.decode(pending_token_, position_)) { broken_ = true; return stop(StopReason::DecodeError); }
            ++position_;
            pending_ = false;
            if (position_ >= counters_.context_tokens) { broken_ = true; return stop(StopReason::Context); }
        }
        std::int32_t token = 0;
        if (!backend_.sample(token)) { broken_ = true; return stop(StopReason::DecodeError); }
        ++counters_.sampled;
        if (!first_token_seen_) { first_token_seen_ = true; first_token_ms_ = clock_.now_ms() - start_ms_; }
        if (backend_.end_of_generation(token)) return stop(StopReason::ModelEog);   // terminal: not decoded
        std::string piece;
        if (!backend_.piece(token, piece)) { broken_ = true; return stop(StopReason::InvalidOutput); }
        ++counters_.accepted;
        ++in_slice;
        if (!piece.empty()) { staging_ += piece; staged_ends_.push_back(staging_.size()); }
        pending_ = true;
        pending_token_ = token;
        StopReason s = StopReason::None;
        if (!commit(s)) { broken_ = true; return stop(s); }
    }
}

bool GenerationTurn::continuable(StopReason& why) const {
    if (last_stop_ != StopReason::StepBudget) { why = last_stop_; return false; }
    if (broken_) { why = StopReason::DecodeError; return false; }
    if (last_slice_bytes_ == 0 || repeated_) { why = StopReason::StepBudget; return false; }   // no progress
    if (counters_.accepted >= limits_.total_tokens) { why = StopReason::TotalTokens; return false; }
    if (position_ + (pending_ ? 1u : 0u) >= counters_.context_tokens) { why = StopReason::Context; return false; }
    if (limits_.deadline_ms != 0 && clock_.now_ms() >= limits_.deadline_ms) { why = StopReason::Deadline; return false; }
    if (body_.size() >= limits_.max_body_bytes) { why = StopReason::OutputBytes; return false; }
    why = StopReason::None;
    return true;
}

GenerationResult GenerationTurn::finalize(StopReason last, StopReason declined, TaskIntent intent, BackendKind backend) {
    GenerationResult r;
    r.intent = intent;
    r.backend = backend;
    counters_.dropped_incomplete_bytes = static_cast<std::uint32_t>(staging_.size());
    staging_.clear();
    staged_ends_.clear();
    StopReason final_stop = last;
    if (last == StopReason::StepBudget) {
        const StopReason d = declined == StopReason::None ? StopReason::TotalTokens : declined;
        r.continuation_declined = d;
        final_stop = (d == StopReason::StepBudget) ? StopReason::TotalTokens : d;
    }
    if (final_stop == StopReason::None) final_stop = StopReason::UnknownLegacy;
    r.check = body_.empty() ? StructureCheck::NotRun : assess_structure(body_, intent);
    r.outcome = classify_outcome(final_stop, !body_.empty(), r.check);
    r.stop = final_stop;
    if (r.outcome == TurnOutcome::Completed || r.outcome == TurnOutcome::Partial || r.outcome == TurnOutcome::Cancelled)
        r.body = body_;
    if (r.outcome == TurnOutcome::Failed) {
        if (final_stop == StopReason::ModelEog || final_stop == StopReason::ConfiguredStop) {
            r.diagnostic = DiagnosticCode::EmptyOutput;
            r.failure = InferenceFailureCode::EmptyOutput;
        } else if (final_stop == StopReason::InvalidOutput) {
            r.failure = InferenceFailureCode::UnsafeOutput;
        } else if (final_stop == StopReason::Context) {
            r.failure = InferenceFailureCode::ContextLimit;
        } else if (final_stop == StopReason::OutputBytes) {
            r.failure = InferenceFailureCode::OutputTooLarge;
        } else {
            r.failure = InferenceFailureCode::BackendError;
        }
    }
    r.counters = counters_;
    r.counters.body_bytes = r.body.size();
    r.timings.first_token_ms = first_token_ms_;
    r.timings.decode_ms = clock_.now_ms() - start_ms_;
    return r;
}

GenerationResult run_generation_turn(GenerationTurn& turn, const ContinuationPlan& plan, TaskIntent intent,
                                     BackendKind backend, const std::atomic<bool>* cancel,
                                     const std::function<bool()>* pressure) {
    StopReason stop = turn.advance(plan.first_tokens, cancel, pressure);
    StopReason declined = StopReason::None;
    std::uint32_t continuations = 0;
    while (stop == StopReason::StepBudget) {
        if (continuations >= plan.max_continuations) { declined = StopReason::TotalTokens; break; }
        StopReason why = StopReason::None;
        if (!turn.continuable(why)) { declined = why; break; }
        ++continuations;
        stop = turn.advance(plan.step_tokens, cancel, pressure);
    }
    return turn.finalize(stop, declined, intent, backend);
}

} // namespace nanshe::core

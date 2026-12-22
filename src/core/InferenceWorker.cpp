#include <core/InferenceWorker.h>
#include <core/ITypedEngine.h>
#include <core/InferencePlanner.h>

#include <chrono>
#include <stdexcept>
#include <utility>

namespace nanshe::core {

InferenceWorker::InferenceWorker(std::unique_ptr<IEngine> engine,
                                 std::size_t max_pending,
                                 std::size_t max_prompt_bytes)
    : queue_(max_pending, max_prompt_bytes), engine_(std::move(engine)),
      max_outstanding_(max_pending + 1) {
    if (!engine_) throw std::invalid_argument("inference worker needs engine ownership");
    worker_ = std::thread([this] { run(); });
}

InferenceWorker::~InferenceWorker() {
    stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
}

InferenceWorker::Ticket InferenceWorker::submit(std::string_view prompt) {
    return submit(prompt, SubmitOptions{});
}

InferenceWorker::Ticket InferenceWorker::submit(std::string_view prompt, const SubmitOptions& options) {
    // Hold our lock while adding both the queue job and its completion promise.
    // The worker can acquire the queue job but cannot deliver before insertion.
    std::lock_guard<std::mutex> lock(mutex_);
    if (outstanding_.size() >= max_outstanding_) {
        return {InferenceDispatchQueue::SubmitStatus::Full, 0, {}};
    }
    return admit(queue_.submit(prompt), options);
}

InferenceWorker::Ticket InferenceWorker::submit_stage(std::string_view system, std::string_view user,
                                                      const SubmitOptions& options) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (outstanding_.size() >= max_outstanding_) {
        return {InferenceDispatchQueue::SubmitStatus::Full, 0, {}};
    }
    return admit(queue_.submit_stage(system, user), options);
}

InferenceWorker::Ticket InferenceWorker::submit_record(std::string_view user, std::string_view assistant, bool partial) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (outstanding_.size() >= max_outstanding_) {
        return {InferenceDispatchQueue::SubmitStatus::Full, 0, {}};
    }
    return admit(queue_.submit_record(user, assistant, partial), SubmitOptions{});
}

// Caller holds mutex_.
InferenceWorker::Ticket InferenceWorker::admit(InferenceDispatchQueue::Submission request,
                                               const SubmitOptions& options) {
    if (request.status != InferenceDispatchQueue::SubmitStatus::Accepted) {
        return {request.status, 0, {}};
    }
    std::promise<Result> completion;
    auto future = completion.get_future().share();
    outstanding_.emplace(request.id, std::move(completion));
    options_.emplace(request.id, options);
    return {request.status, request.id, std::move(future)};
}

bool InferenceWorker::cancel_active(std::uint64_t id) {
    if (id == 0 || active_id_.load() != id) return false;
    active_cancel_.store(true);
    return true;
}

bool InferenceWorker::cancel_pending(std::uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!queue_.cancel_pending(id)) return false;
    const auto it = outstanding_.find(id);
    if (it != outstanding_.end()) {
        it->second.set_value({ResultCode::Cancelled, {}});
        outstanding_.erase(it);
    }
    options_.erase(id);
    return true;
}

std::size_t InferenceWorker::request_stop(InferenceDispatchQueue::StopMode mode) {
    // Nonblocking stop: the dedicated worker will finish active decoding.
    return queue_.request_stop(mode);
}

void InferenceWorker::stop_and_join(InferenceDispatchQueue::StopMode mode) {
    request_stop(mode);
    if (worker_.joinable()) worker_.join();
    cancel_unresolved();
}

bool InferenceWorker::has_inflight() const { return queue_.has_inflight(); }
bool InferenceWorker::is_closed() const { return queue_.is_closed(); }

void InferenceWorker::run() noexcept {
    using Queue = InferenceDispatchQueue;
    for (;;) {
        Queue::Job job;
        const auto status = queue_.wait_next(job, std::chrono::seconds(30));
        if (status == Queue::TakeStatus::Stopped) break;
        if (status != Queue::TakeStatus::Acquired) continue;
        Result outcome;
        SubmitOptions options;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto found = options_.find(job.id);
            if (found != options_.end()) { options = found->second; options_.erase(found); }
        }
        active_cancel_.store(false);
        active_id_.store(job.id);
        try {
            if (job.kind == InferenceDispatchQueue::Job::Kind::Record) {
                auto* typed = dynamic_cast<ITypedEngine*>(engine_.get());
                const bool stored = typed && typed->record_turn(job.prompt, job.system, job.partial);
                outcome.code = stored ? ResultCode::Completed : ResultCode::Failed;
                outcome.failure = stored ? InferenceFailureCode::None : InferenceFailureCode::InvalidInput;
            } else if (auto* typed = dynamic_cast<ITypedEngine*>(engine_.get())) {
                TypedTurnOptions turn;
                turn.adaptive = options.adaptive;
                turn.intent = options.intent ? *options.intent
                                             : (options.adaptive ? classify_intent(job.prompt) : TaskIntent::QuickChat);
                turn.client_max_body_bytes = options.client_max_body_bytes;
                turn.client_deadline_ms = options.client_deadline_ms;
                turn.cancel = &active_cancel_;
                turn.pressure = options.pressure;
                turn.max_total_tokens = options.token_ceiling;
                outcome.typed = job.kind == InferenceDispatchQueue::Job::Kind::Stage
                                    ? typed->generate_stage(job.system, job.prompt, turn)
                                    : typed->generate_turn(job.prompt, turn);
                outcome.has_typed = true;
                switch (outcome.typed.outcome) {
                case TurnOutcome::Completed:
                case TurnOutcome::Partial:
                    outcome.code = ResultCode::Completed;
                    outcome.text = outcome.typed.body;
                    break;
                case TurnOutcome::Cancelled:
                    outcome.code = ResultCode::Cancelled;
                    break;
                case TurnOutcome::Refused:
                case TurnOutcome::Failed:
                    outcome.code = ResultCode::Failed;
                    outcome.failure = outcome.typed.failure == InferenceFailureCode::None
                        ? InferenceFailureCode::BackendError : outcome.typed.failure;
                    break;
                }
            } else if (job.kind == InferenceDispatchQueue::Job::Kind::Stage) {
                outcome = {ResultCode::Failed, {}, InferenceFailureCode::InvalidInput};
            } else {
                outcome.text = engine_->predict_next_sequence(job.prompt);
                outcome.code = ResultCode::Completed;
            }
        } catch (const InferenceFailure& failure) {
            // Only a fixed enum crosses the worker; no exception text.
            outcome = {ResultCode::Failed, {}, failure.code()};
        } catch (...) {
            // Backend exception details are never sent to callers.
            outcome = {ResultCode::Failed, {}, InferenceFailureCode::BackendError};
        }
        active_id_.store(0);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto it = outstanding_.find(job.id);
            if (it != outstanding_.end()) {
                it->second.set_value(std::move(outcome));
                outstanding_.erase(it);
            }
        }
        (void) queue_.finish(job.id);
    }
    cancel_unresolved();
}

void InferenceWorker::cancel_unresolved() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& item : outstanding_) {
        try { item.second.set_value({ResultCode::Cancelled, {}}); }
        catch (...) {} // Cleanup path must never throw.
    }
    outstanding_.clear();
    options_.clear();
}

} // namespace nanshe::core

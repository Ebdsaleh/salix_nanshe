#include <core/InferenceWorker.h>
#include <core/ITypedEngine.h>
#include <core/InferencePlanner.h>

#include <chrono>
#include <random>
#include <stdexcept>
#include <utility>

namespace nanshe::core {

namespace {
std::uint64_t new_instance() {
    // Distinguishes worker instances (stale tickets after a restart). Not a security token: a
    // cross-process session nonce must come from the OS CSPRNG at the transport layer.
    std::random_device rd;
    std::uint64_t v = (static_cast<std::uint64_t>(rd()) << 32) ^ rd();
    v ^= static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    return v == 0 ? 1 : v;
}
} // namespace

InferenceWorker::InferenceWorker(std::unique_ptr<IEngine> engine,
                                 std::size_t max_pending,
                                 std::size_t max_prompt_bytes, InferenceDispatchQueue::Domain domain)
    : InferenceWorker(std::move(engine), max_pending, max_prompt_bytes, WorkerTestObservers{}, domain) {}

InferenceWorker::InferenceWorker(std::unique_ptr<IEngine> engine,
                                 std::size_t max_pending,
                                 std::size_t max_prompt_bytes,
                                 const WorkerTestObservers& observers, InferenceDispatchQueue::Domain domain)
    : queue_(max_pending, max_prompt_bytes, domain), engine_(std::move(engine)),
      max_outstanding_(max_pending + 1), instance_(new_instance()), observers_(observers) {
    if (!engine_) throw std::invalid_argument("inference worker needs engine ownership");
    typed_ = dynamic_cast<ITypedEngine*>(engine_.get());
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
        return {InferenceDispatchQueue::SubmitStatus::Full, 0, {}, 0};
    }
    return admit(queue_.submit(prompt), options, typed_ != nullptr);
}

InferenceWorker::Ticket InferenceWorker::submit_stage(std::string_view system, std::string_view user,
                                                      const SubmitOptions& options) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (outstanding_.size() >= max_outstanding_) {
        return {InferenceDispatchQueue::SubmitStatus::Full, 0, {}, 0};
    }
    return admit(queue_.submit_stage(system, user), options, typed_ != nullptr);
}

InferenceWorker::Ticket InferenceWorker::submit_record(std::string_view user, std::string_view assistant, bool partial) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (outstanding_.size() >= max_outstanding_) {
        return {InferenceDispatchQueue::SubmitStatus::Full, 0, {}, 0};
    }
    return admit(queue_.submit_record(user, assistant, partial), SubmitOptions{}, false);
}

// Caller holds mutex_.
InferenceWorker::Ticket InferenceWorker::admit(InferenceDispatchQueue::Submission request,
                                               const SubmitOptions& options, bool cancellable) {
    if (request.status != InferenceDispatchQueue::SubmitStatus::Accepted) {
        return {request.status, 0, {}, 0};
    }
    Slot slot;
    slot.options = options;
    slot.cancellable = cancellable;
    auto future = slot.completion.get_future().share();
    outstanding_.emplace(request.id, std::move(slot));
    if (request.id > last_issued_) last_issued_ = request.id;
    return {request.status, request.id, std::move(future), instance_};
}

InferenceWorker::FinalOutcome InferenceWorker::final_of(const Result& r) noexcept {
    if (r.has_typed) {
        switch (r.typed.outcome) {
        case TurnOutcome::Completed: return FinalOutcome::Completed;
        case TurnOutcome::Partial: return FinalOutcome::Partial;
        case TurnOutcome::Cancelled: return FinalOutcome::Cancelled;
        case TurnOutcome::Refused: return FinalOutcome::Refused;
        case TurnOutcome::Failed: return FinalOutcome::Failed;
        }
        return FinalOutcome::Failed;
    }
    switch (r.code) {
    case ResultCode::Completed: return FinalOutcome::Completed;
    case ResultCode::Cancelled: return FinalOutcome::Cancelled;
    case ResultCode::Failed: return FinalOutcome::Failed;
    }
    return FinalOutcome::Failed;
}

void InferenceWorker::remember_final(std::uint64_t id, FinalOutcome outcome, bool cancel_requested) {
    if (finals_.size() >= kRetainedFinals) finals_.pop_front();
    finals_.push_back({id, outcome, cancel_requested});
}

InferenceWorker::CancelResult InferenceWorker::cancel(std::uint64_t instance, std::uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return cancel_locked(instance, id).result;
}

InferenceWorker::CancelObservation InferenceWorker::cancel_observe(std::uint64_t instance, std::uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return cancel_locked(instance, id);
}

InferenceWorker::CancelObservation InferenceWorker::cancel_locked(std::uint64_t instance, std::uint64_t id) {
    if (instance != instance_) return {CancelResult::WrongInstance, RequestPhase::Unknown};
    if (id == 0 || id > last_issued_) return {CancelResult::UnknownRequest, RequestPhase::Unknown};
    const auto it = outstanding_.find(id);
    if (it == outstanding_.end()) return {CancelResult::AlreadyFinished, RequestPhase::Finished};
    Slot& slot = it->second;
    const RequestPhase phase = slot.phase;
    if (phase == RequestPhase::Queued) {
        if (queue_.cancel_pending(id)) {
            Result settled{ResultCode::Cancelled, {}};
            settled.origin = SettlementOrigin::CancelledBeforeEngine;
            settled.cancel_recorded = true;
            settled.settled_instance = instance_;
            settled.settled_ticket = id;
            remember_final(id, FinalOutcome::Cancelled, true);
            slot.completion.set_value(std::move(settled));
            outstanding_.erase(it);
            mark_retired_locked(id);   // the queue removal itself released the slot
            return {CancelResult::CancelledBeforeStart, RequestPhase::Finished};
        }
        // Already handed to the worker thread, which has not started it yet: it checks the
        // flag before calling the engine and then reports Cancelled without decoding.
        if (slot.cancel_requested) return {CancelResult::AlreadyRequested, phase};
        slot.cancel_requested = true;
        slot.cancel->store(true);
        return {CancelResult::CancelRequested, phase};
    }
    if (!slot.cancellable) return {CancelResult::NotCancellable, phase};
    if (slot.cancel_requested) return {CancelResult::AlreadyRequested, phase};
    slot.cancel_requested = true;
    slot.cancel->store(true);
    return {CancelResult::CancelRequested, phase};
}

InferenceWorker::RequestStatus InferenceWorker::status(std::uint64_t instance, std::uint64_t id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    RequestStatus st;
    if (instance != instance_ || id == 0 || id > last_issued_) return st;
    const auto it = outstanding_.find(id);
    if (it != outstanding_.end()) {
        st.phase = it->second.phase;
        st.cancel_requested = it->second.cancel_requested;
        return st;
    }
    st.phase = RequestPhase::Finished;
    for (const Final& f : finals_) {
        if (f.id == id) {
            st.outcome = f.outcome;
            st.cancel_requested = f.cancel_requested;
            st.outcome_retained = true;
        }
    }
    return st;
}

ModelResidency InferenceWorker::model_residency() const noexcept {
    return typed_ ? typed_->residency() : ModelResidency{};
}

bool InferenceWorker::cancel_active(std::uint64_t id) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = outstanding_.find(id);
        if (id == 0 || it == outstanding_.end() || it->second.phase != RequestPhase::Running) return false;
    }
    const CancelResult r = cancel(instance_, id);
    return r == CancelResult::CancelRequested || r == CancelResult::AlreadyRequested;
}

bool InferenceWorker::cancel_pending(std::uint64_t id) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = outstanding_.find(id);
        if (id == 0 || it == outstanding_.end() || it->second.phase != RequestPhase::Queued) return false;
    }
    return cancel(instance_, id) == CancelResult::CancelledBeforeStart;
}

std::size_t InferenceWorker::request_stop(InferenceDispatchQueue::StopMode mode) {
    // Nonblocking stop: the dedicated worker will finish active decoding.
    const std::size_t discarded = queue_.request_stop(mode);
    { std::lock_guard<std::mutex> lock(mutex_); }   // order the stop before any waiter re-check
    if (observers_.retirement_stop_notify != nullptr)
        observers_.retirement_stop_notify(observers_.context, retirement_cv_);   // test hook notifies this cv
    else
        retirement_cv_.notify_all();                   // a stop wakes every retirement waiter
    return discarded;
}

void InferenceWorker::mark_retired_locked(std::uint64_t id) noexcept {
    retired_ticket_id_ = id;
    retirement_cv_.notify_all();
}

bool InferenceWorker::wait_retired(const Ticket& ticket, std::chrono::milliseconds slice) const {
    if (slice.count() <= 0) return false;
    if (slice > std::chrono::milliseconds(100)) slice = std::chrono::milliseconds(100);
    std::unique_lock<std::mutex> lock(mutex_);
    if (ticket.instance != instance_ || ticket.id == 0 || ticket.id > last_issued_) return false;
    // Only a positive release recorded for exactly this ticket counts; settlement, a ready
    // future, the status ring or a newer ticket's release never do. A stop ends the wait.
    retirement_cv_.wait_for(lock, slice, [&] { return retired_ticket_id_ == ticket.id || queue_.is_closed(); });
    return retired_ticket_id_ == ticket.id;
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
        if (observers_.after_acquire) observers_.after_acquire(observers_.context, job.id);
        Result outcome;
        SubmitOptions options;
        std::shared_ptr<std::atomic<bool>> cancel_flag;
        bool cancelled_before_start = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto found = outstanding_.find(job.id);
            if (found != outstanding_.end()) {
                found->second.phase = RequestPhase::Running;
                options = found->second.options;
                cancel_flag = found->second.cancel;
                cancelled_before_start = found->second.cancel_requested;
            }
        }
        if (!cancel_flag) cancel_flag = std::make_shared<std::atomic<bool>>(false);
        // An exception is a typed-engine exception only for a typed generation job; anything
        // else (legacy engine, record job) has no Profile 1 meaning.
        const SettlementOrigin exception_origin =
            (typed_ != nullptr && job.kind != InferenceDispatchQueue::Job::Kind::Record)
                ? SettlementOrigin::EngineException : SettlementOrigin::UnsupportedLegacy;
        try {
            if (cancelled_before_start) {
                // Cancelled in the instant between leaving the queue and starting: no decode,
                // nothing recorded, an honest Cancelled result.
                outcome = {ResultCode::Cancelled, {}};
                outcome.origin = SettlementOrigin::CancelledBeforeEngine;
            } else if (job.kind == InferenceDispatchQueue::Job::Kind::Record) {
                auto* typed = dynamic_cast<ITypedEngine*>(engine_.get());
                const bool stored = typed && typed->record_turn(job.prompt, job.system, job.partial);
                outcome.code = stored ? ResultCode::Completed : ResultCode::Failed;
                outcome.failure = stored ? InferenceFailureCode::None : InferenceFailureCode::InvalidInput;
                outcome.origin = SettlementOrigin::UnsupportedLegacy;
            } else if (auto* typed = dynamic_cast<ITypedEngine*>(engine_.get())) {
                TypedTurnOptions turn;
                turn.adaptive = options.adaptive;
                turn.intent = options.intent ? *options.intent
                                             : (options.adaptive ? classify_intent(job.prompt) : TaskIntent::QuickChat);
                turn.client_max_body_bytes = options.client_max_body_bytes;
                turn.client_deadline_ms = options.client_deadline_ms;
                turn.cancel = cancel_flag.get();
                turn.pressure = options.pressure;
                turn.preview = options.preview;
                turn.max_total_tokens = options.token_ceiling;
                outcome.typed = job.kind == InferenceDispatchQueue::Job::Kind::Stage
                                    ? typed->generate_stage(job.system, job.prompt, turn)
                                    : typed->generate_turn(job.prompt, turn);
                outcome.has_typed = true;
                outcome.origin = SettlementOrigin::TypedEngine;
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
                outcome.origin = SettlementOrigin::UnsupportedLegacy;
            } else {
                outcome.text = engine_->predict_next_sequence(job.prompt);
                outcome.code = ResultCode::Completed;
                outcome.origin = SettlementOrigin::UnsupportedLegacy;
            }
        } catch (const InferenceFailure& failure) {
            // Only a fixed enum crosses the worker; no exception text.
            outcome = {ResultCode::Failed, {}, failure.code()};
            outcome.origin = exception_origin;
        } catch (...) {
            // Backend exception details are never sent to callers.
            outcome = {ResultCode::Failed, {}, InferenceFailureCode::BackendError};
            outcome.origin = exception_origin;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto it = outstanding_.find(job.id);
            if (it != outstanding_.end()) {
                remember_final(job.id, final_of(outcome), it->second.cancel_requested);
                // Settlement facts are fixed in the same critical section, before readiness.
                outcome.cancel_recorded = it->second.cancel_requested;
                outcome.settled_instance = instance_;
                outcome.settled_ticket = job.id;
                it->second.completion.set_value(std::move(outcome));
                outstanding_.erase(it);
            }
        }
        if (queue_.finish(job.id)) {   // positive release of this ticket's slot only
            std::lock_guard<std::mutex> lock(mutex_);
            mark_retired_locked(job.id);
        }
        if (observers_.after_retire) observers_.after_retire(observers_.context, job.id);
    }
    cancel_unresolved();
}

void InferenceWorker::cancel_unresolved() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& item : outstanding_) {
        try {
            Result settled{ResultCode::Cancelled, {}};
            settled.origin = SettlementOrigin::WorkerShutdown;
            settled.cancel_recorded = item.second.cancel_requested;
            settled.settled_instance = instance_;
            settled.settled_ticket = item.first;
            remember_final(item.first, FinalOutcome::Cancelled, item.second.cancel_requested);
            item.second.completion.set_value(std::move(settled));
        } catch (...) {} // Cleanup path must never throw.
    }
    outstanding_.clear();
}

const char* request_phase_name(InferenceWorker::RequestPhase p) noexcept {
    switch (p) {
    case InferenceWorker::RequestPhase::Unknown: return "unknown";
    case InferenceWorker::RequestPhase::Queued: return "queued";
    case InferenceWorker::RequestPhase::Running: return "running";
    case InferenceWorker::RequestPhase::Finished: return "finished";
    }
    return "unknown";
}

const char* final_outcome_name(InferenceWorker::FinalOutcome o) noexcept {
    switch (o) {
    case InferenceWorker::FinalOutcome::None: return "none";
    case InferenceWorker::FinalOutcome::Completed: return "completed";
    case InferenceWorker::FinalOutcome::Partial: return "partial";
    case InferenceWorker::FinalOutcome::Cancelled: return "cancelled";
    case InferenceWorker::FinalOutcome::Failed: return "failed";
    case InferenceWorker::FinalOutcome::Refused: return "refused";
    }
    return "none";
}

const char* cancel_result_name(InferenceWorker::CancelResult r) noexcept {
    switch (r) {
    case InferenceWorker::CancelResult::CancelledBeforeStart: return "cancelled-before-start";
    case InferenceWorker::CancelResult::CancelRequested: return "cancel-requested";
    case InferenceWorker::CancelResult::AlreadyRequested: return "already-requested";
    case InferenceWorker::CancelResult::AlreadyFinished: return "already-finished";
    case InferenceWorker::CancelResult::NotCancellable: return "not-cancellable";
    case InferenceWorker::CancelResult::UnknownRequest: return "unknown-request";
    case InferenceWorker::CancelResult::WrongInstance: return "wrong-instance";
    }
    return "unknown-request";
}

} // namespace nanshe::core

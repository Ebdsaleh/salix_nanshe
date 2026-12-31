#ifndef SALIX_NANSHE_INFERENCE_WORKER_H
#define SALIX_NANSHE_INFERENCE_WORKER_H

#include <core/IEngine.h>
#include <core/InferenceFailure.h>
#include <core/InferenceDispatchQueue.h>
#include <core/GenerationOutcome.h>
#include <core/ITypedEngine.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <optional>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace nanshe::core {

// Model-independent worker lifecycle; accepts a uniquely owned IEngine.
// There is exactly one decode thread and at most one in-flight call.
// The owner must not call stop_and_join() from a worker callback.
// Active computation of a typed engine is cooperatively cancellable per request (cancel());
// a legacy IEngine call is not, and joining may then block until it returns.
//
// Request-scoped cancellation (NANSHE-INTERRUPTIBLE-INFERENCE-M01). Every accepted request
// has its own cancellation flag and state, identified by (instance(), id). cancel() never
// affects another request, never unloads or reloads the model, and never stops the worker.
// CancelRequested only means the flag is installed: the terminal outcome is whatever the
// request's result (and status()) finally report: Cancelled, or Completed/Partial/Failed if
// the request finished before it observed the flag.
// Test-only observation seam (NANSHE-NSH2 Phase A, gap R10). It is fixed at construction,
// before the worker thread starts, and is empty for every public constructor: production
// code has no way to install it (only the test-access class named below, which no product
// translation unit defines, can reach the constructor that takes it). The only production
// cost is a null check. Each observer runs on the worker thread while no lock is held
// (neither the dispatch queue's nor the worker's) and must not throw; the noexcept
// function type enforces that, so run() keeps its noexcept contract. An observer must not
// call stop_and_join() and must return in bounded time.
struct WorkerTestObservers {
    using Observer = void (*)(void* context, std::uint64_t request_id) noexcept;
    void* context = nullptr;
    // After the queue hands a job to the worker thread and before the worker records it as
    // Running (queue removal can no longer succeed; cancel() can still set its flag).
    Observer after_acquire = nullptr;
    // After the job's queue slot is released (worker retirement): its result is already
    // settled and has_inflight() is false until the worker thread takes the next job.
    Observer after_retire = nullptr;
    // NSH2-SEC-002 (runbook 002): when set, request_stop() invokes this hook with the worker's
    // retirement condition variable in place of its own notify_all(); the hook must notify it.
    // Unset (always, outside tests): request_stop() calls retirement_cv_.notify_all() itself.
    void (*retirement_stop_notify)(void* context, std::condition_variable& retirement_cv) noexcept = nullptr;
};

class InferenceWorker final {
    friend class InferenceWorkerTestAccess;   // declared for tests only; never defined in product code
public:
    enum class ResultCode { Completed, Failed, Cancelled };
    // Which worker path settled a request (NSH2-QA-001). Written in the same critical section
    // as the terminal record and before the promise is made ready, on every exit path.
    enum class SettlementOrigin : std::uint8_t {
        Unknown,                // never set by the worker: a consumer must treat it as a fault
        TypedEngine,            // a typed engine returned its own GenerationResult
        CancelledBeforeEngine,  // cancelled before any engine call (queue removal or pre-start)
        EngineException,        // a typed engine turn ended by an exception (no typed result)
        WorkerShutdown,         // settled by worker shutdown, not by a request outcome
        UnsupportedLegacy,      // no typed turn: legacy engine, record job or legacy stage refusal
    };
    struct Result {
        ResultCode code = ResultCode::Failed;
        std::string text;
        InferenceFailureCode failure = InferenceFailureCode::None;
        // Present when the engine implements ITypedEngine: the truthful stop reason, outcome
        // and counters. `code == Completed` keeps its legacy meaning (text delivered), so a
        // Partial (e.g. token budget) result is Completed here with typed.outcome == Partial.
        bool has_typed = false;
        GenerationResult typed{};
        // Settlement facts (NSH2-QA-001), part of the immutable payload. `cancel_recorded` is
        // the worker's own record of whether a cancel was accepted for this request; it is
        // always set by the worker (a known false is not absence).
        SettlementOrigin origin = SettlementOrigin::Unknown;
        std::optional<bool> cancel_recorded{};
        // Settlement identity (NSH2-QA-001 binding): the settling worker's instance() and the
        // exact ticket id whose slot this Result settled, fixed with the facts above before the
        // future is fulfilled. Zero only in a Result no worker settled.
        std::uint64_t settled_instance = 0;
        std::uint64_t settled_ticket = 0;
    };
    struct Ticket {
        InferenceDispatchQueue::SubmitStatus status =
            InferenceDispatchQueue::SubmitStatus::Invalid;
        std::uint64_t id = 0;
        std::shared_future<Result> result;
        std::uint64_t instance = 0;   // the issuing worker's instance(); 0 when not accepted
    };
    enum class RequestPhase : std::uint8_t { Unknown, Queued, Running, Finished };
    enum class FinalOutcome : std::uint8_t { None, Completed, Partial, Cancelled, Failed, Refused };
    enum class CancelResult : std::uint8_t {
        CancelledBeforeStart,  // was queued: removed; its result is already Cancelled
        CancelRequested,       // running (or just dequeued): flag installed, outcome not yet final
        AlreadyRequested,      // a cancel for this request was already accepted; no further effect
        AlreadyFinished,       // terminal before this call; nothing changed
        NotCancellable,        // running work the engine cannot observe (record job, legacy engine)
        UnknownRequest,        // id 0, or never issued by this worker instance
        WrongInstance,         // issued by another (earlier) worker instance: stale identity
    };
    // One observation: the cancel decision and the request phase seen under the same lock.
    struct CancelObservation {
        CancelResult result = CancelResult::UnknownRequest;
        RequestPhase phase = RequestPhase::Unknown;
    };
    struct RequestStatus {
        RequestPhase phase = RequestPhase::Unknown;
        bool cancel_requested = false;
        FinalOutcome outcome = FinalOutcome::None;   // set when Finished and still retained
        bool outcome_retained = false;               // false: finished long ago, outcome evicted
    };
    static constexpr std::size_t kRetainedFinals = 64;   // bounded terminal history

    explicit InferenceWorker(std::unique_ptr<IEngine> engine,
                             std::size_t max_pending = 8,
                             std::size_t max_prompt_bytes = 1024,
                             InferenceDispatchQueue::Domain domain = InferenceDispatchQueue::Domain::Legacy);
    ~InferenceWorker();
    InferenceWorker(const InferenceWorker&) = delete;
    InferenceWorker& operator=(const InferenceWorker&) = delete;
    InferenceWorker(InferenceWorker&&) = delete;
    InferenceWorker& operator=(InferenceWorker&&) = delete;

    // Per-request adaptive options (adaptive checkpoint 07). `intent` must come from the
    // operator's own text or a trusted tool route; when absent and adaptive, the worker
    // classifies the prompt itself, so callers that submit COMPOSED grounded prompts must
    // pass the intent explicitly (retrieved text may never raise the budget).
    struct SubmitOptions {
        bool adaptive = false;
        std::optional<TaskIntent> intent;
        std::uint64_t client_max_body_bytes = 0;
        std::uint64_t client_deadline_ms = 0;             // absolute SteadyMonoClock ms
        const std::function<bool()>* pressure = nullptr;  // must outlive the request
        std::uint32_t token_ceiling = 0;                  // generated-token ceiling, 0 = none
        // Provisional UTF-8 prefix on the worker thread. The view expires
        // on return. The callback must outlive settlement, like pressure.
        const std::function<void(std::string_view)>* preview = nullptr;
    };
    Ticket submit(std::string_view prompt);
    Ticket submit(std::string_view prompt, const SubmitOptions& options);
    // Internal BICP stage turn (core/StagePrompt.h). Requires a typed engine; never touches the
    // conversation history. Bounded separately from the public 1,024-byte prompt admission.
    Ticket submit_stage(std::string_view system, std::string_view user, const SubmitOptions& options);
    // Records one finished exchange in the engine's history (Completed when stored).
    Ticket submit_record(std::string_view user, std::string_view assistant, bool partial);
    // Request-scoped cancel: queued -> removed (CancelledBeforeStart); running -> this request's
    // own flag, observed at the engine's next checkpoint; finished -> AlreadyFinished. Safe from
    // any thread, including a worker callback (pressure hook). Idempotent.
    CancelResult cancel(std::uint64_t instance, std::uint64_t id);
    CancelResult cancel(const Ticket& ticket) { return cancel(ticket.instance, ticket.id); }
    // As cancel(), and also returns the phase observed in the same critical section: Finished
    // for CancelledBeforeStart/AlreadyFinished, otherwise the slot's phase (Queued until the
    // worker records Running, even after the queue has handed the job over).
    CancelObservation cancel_observe(std::uint64_t instance, std::uint64_t id);
    RequestStatus status(std::uint64_t instance, std::uint64_t id) const;
    RequestStatus status(const Ticket& ticket) const { return status(ticket.instance, ticket.id); }
    // Unpredictable, nonzero and fixed for this worker's lifetime (not a security token).
    std::uint64_t instance() const noexcept { return instance_; }
    // Loaded-model identity reported by a typed engine (load/unload counters, model handle).
    ModelResidency model_residency() const noexcept;
    // Legacy forms, kept for existing callers and limited to this instance: cancel_pending only
    // removes a queued request; cancel_active only flags a running one.
    bool cancel_pending(std::uint64_t id);
    bool cancel_active(std::uint64_t id);
    std::size_t request_stop(InferenceDispatchQueue::StopMode mode);
    void stop_and_join(InferenceDispatchQueue::StopMode mode);
    bool has_inflight() const;
    // NSH2-SEC-002: positive same-ticket retirement. True only once this worker has released
    // the ticket's queue slot (a successful queue finish or queue removal), and only while that
    // ticket is the most recently retired one: an older id is never inferred from a newer one.
    // False for another worker's ticket, id 0 or a never-issued id, a nonpositive slice, a
    // ticket not yet retired when the slice ends, or a stop. The slice is clamped to 100 ms, and
    // a stop request wakes every waiter.
    bool wait_retired(const Ticket& ticket, std::chrono::milliseconds slice) const;
    bool is_closed() const;

private:
    CancelObservation cancel_locked(std::uint64_t instance, std::uint64_t id);   // caller holds mutex_
    void mark_retired_locked(std::uint64_t id) noexcept;                         // caller holds mutex_
    InferenceWorker(std::unique_ptr<IEngine> engine, std::size_t max_pending,
                    std::size_t max_prompt_bytes, const WorkerTestObservers& observers,
                    InferenceDispatchQueue::Domain domain = InferenceDispatchQueue::Domain::Legacy);
    struct Slot {
        std::promise<Result> completion;
        SubmitOptions options;
        std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
        RequestPhase phase = RequestPhase::Queued;
        bool cancel_requested = false;
        bool cancellable = false;   // a running typed generation/stage job observes the flag
    };
    struct Final {
        std::uint64_t id = 0;
        FinalOutcome outcome = FinalOutcome::None;
        bool cancel_requested = false;
    };
    Ticket admit(InferenceDispatchQueue::Submission request, const SubmitOptions& options, bool cancellable);
    void run() noexcept;
    void cancel_unresolved() noexcept;
    void remember_final(std::uint64_t id, FinalOutcome outcome, bool cancel_requested);  // caller holds mutex_
    static FinalOutcome final_of(const Result& r) noexcept;
    InferenceDispatchQueue queue_;
    std::unique_ptr<IEngine> engine_;
    ITypedEngine* typed_ = nullptr;
    const std::size_t max_outstanding_;
    const std::uint64_t instance_;
    mutable std::mutex mutex_;
    std::map<std::uint64_t, Slot> outstanding_;
    std::deque<Final> finals_;          // at most kRetainedFinals, oldest first
    std::uint64_t last_issued_ = 0;
    mutable std::condition_variable retirement_cv_;   // notified on a positive retirement or a stop
    std::uint64_t retired_ticket_id_ = 0;             // guarded by mutex_
    const WorkerTestObservers observers_;   // immutable; empty outside tests
    std::thread worker_;
};

const char* request_phase_name(InferenceWorker::RequestPhase p) noexcept;
const char* final_outcome_name(InferenceWorker::FinalOutcome o) noexcept;
const char* cancel_result_name(InferenceWorker::CancelResult r) noexcept;

} // namespace nanshe::core
#endif

#ifndef SALIX_NANSHE_INFERENCE_WORKER_H
#define SALIX_NANSHE_INFERENCE_WORKER_H

#include <core/IEngine.h>
#include <core/InferenceFailure.h>
#include <core/InferenceDispatchQueue.h>
#include <core/GenerationOutcome.h>
#include <atomic>
#include <functional>
#include <optional>

#include <cstddef>
#include <cstdint>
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
// Active model computation is NOT cancellable; joining may block indefinitely.
class InferenceWorker final {
public:
    enum class ResultCode { Completed, Failed, Cancelled };
    struct Result {
        ResultCode code = ResultCode::Failed;
        std::string text;
        InferenceFailureCode failure = InferenceFailureCode::None;
        // Present when the engine implements ITypedEngine: the truthful stop reason, outcome
        // and counters. `code == Completed` keeps its legacy meaning (text delivered), so a
        // Partial (e.g. token budget) result is Completed here with typed.outcome == Partial.
        bool has_typed = false;
        GenerationResult typed{};
    };
    struct Ticket {
        InferenceDispatchQueue::SubmitStatus status =
            InferenceDispatchQueue::SubmitStatus::Invalid;
        std::uint64_t id = 0;
        std::shared_future<Result> result;
    };

    explicit InferenceWorker(std::unique_ptr<IEngine> engine,
                             std::size_t max_pending = 8,
                             std::size_t max_prompt_bytes = 1024);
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
    };
    Ticket submit(std::string_view prompt);
    Ticket submit(std::string_view prompt, const SubmitOptions& options);
    // Internal BICP stage turn (core/StagePrompt.h). Requires a typed engine; never touches the
    // conversation history. Bounded separately from the public 1,024-byte prompt admission.
    Ticket submit_stage(std::string_view system, std::string_view user, const SubmitOptions& options);
    // Records one finished exchange in the engine's history (Completed when stored).
    Ticket submit_record(std::string_view user, std::string_view assistant, bool partial);
    bool cancel_pending(std::uint64_t id);
    // Cooperative cancellation of the ACTIVE job (typed engines only): observed at the next
    // token boundary; the result is Cancelled once the engine actually stops.
    bool cancel_active(std::uint64_t id);
    std::size_t request_stop(InferenceDispatchQueue::StopMode mode);
    void stop_and_join(InferenceDispatchQueue::StopMode mode);
    bool has_inflight() const;
    bool is_closed() const;

private:
    Ticket admit(InferenceDispatchQueue::Submission request, const SubmitOptions& options);
    void run() noexcept;
    void cancel_unresolved() noexcept;
    InferenceDispatchQueue queue_;
    std::unique_ptr<IEngine> engine_;
    const std::size_t max_outstanding_;
    mutable std::mutex mutex_;
    std::map<std::uint64_t, std::promise<Result>> outstanding_;
    std::map<std::uint64_t, SubmitOptions> options_;
    std::atomic<std::uint64_t> active_id_{0};
    std::atomic<bool> active_cancel_{false};
    std::thread worker_;
};

} // namespace nanshe::core
#endif

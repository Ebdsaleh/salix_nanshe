#ifndef SALIX_NANSHE_INFERENCE_WORKER_H
#define SALIX_NANSHE_INFERENCE_WORKER_H

#include <core/IEngine.h>
#include <core/InferenceFailure.h>
#include <core/InferenceDispatchQueue.h>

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

    Ticket submit(std::string_view prompt);
    bool cancel_pending(std::uint64_t id);
    std::size_t request_stop(InferenceDispatchQueue::StopMode mode);
    void stop_and_join(InferenceDispatchQueue::StopMode mode);
    bool has_inflight() const;
    bool is_closed() const;

private:
    void run() noexcept;
    void cancel_unresolved() noexcept;
    InferenceDispatchQueue queue_;
    std::unique_ptr<IEngine> engine_;
    const std::size_t max_outstanding_;
    mutable std::mutex mutex_;
    std::map<std::uint64_t, std::promise<Result>> outstanding_;
    std::thread worker_;
};

} // namespace nanshe::core
#endif

#ifndef SALIX_NANSHE_INFERENCE_DISPATCH_QUEUE_H
#define SALIX_NANSHE_INFERENCE_DISPATCH_QUEUE_H

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>

namespace nanshe::core {

// A bounded, model-free admission queue. One in-flight job at a time.
// Does not own threads, model instances, sessions, sockets or cancellation.
class InferenceDispatchQueue final {
public:
    struct Job {
        std::uint64_t id = 0;
        std::string prompt;          // public prompt, or the stage user message
        std::string system{};        // stage only: trusted fixed instruction
        bool stage = false;          // internal BICP stage turn (stateless, no history)
    };
    enum class SubmitStatus { Accepted, Invalid, Full, Closed };
    struct Submission {
        SubmitStatus status = SubmitStatus::Invalid;
        std::uint64_t id = 0;
    };
    enum class TakeStatus { Acquired, TimedOut, Stopped, Busy };
    enum class StopMode { Drain, DiscardPending };

    explicit InferenceDispatchQueue(std::size_t max_pending = 8,
                                    std::size_t max_prompt_bytes = 1024);

    Submission submit(std::string_view prompt);
    // Internal BICP stage seam: bounded by kMaxStageSystemBytes / kMaxStageUserBytes, not by
    // the public max_prompt_bytes. Same FIFO, same single worker (no second scheduler).
    Submission submit_stage(std::string_view system, std::string_view user);
    TakeStatus wait_next(Job& result, std::chrono::milliseconds timeout);
    bool finish(std::uint64_t job_id);
    bool cancel_pending(std::uint64_t job_id);
    std::size_t request_stop(StopMode mode);
    bool wait_idle_for(std::chrono::milliseconds timeout);

    std::size_t pending_count() const;
    bool has_inflight() const;
    bool is_closed() const;

private:
    Submission enqueue(Job job);
    enum class State { Open, Draining, Discarding };
    const std::size_t max_pending_;
    const std::size_t max_prompt_bytes_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Job> queue_;
    std::uint64_t next_id_ = 1;
    std::uint64_t inflight_id_ = 0;
    State state_ = State::Open;
};

} // namespace nanshe::core
#endif

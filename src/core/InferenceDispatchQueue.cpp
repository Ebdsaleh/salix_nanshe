#include <core/InferenceDispatchQueue.h>
#include <core/StagePrompt.h>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace nanshe::core {

InferenceDispatchQueue::InferenceDispatchQueue(std::size_t max_pending,
                                               std::size_t max_prompt_bytes, Domain domain)
    : max_pending_(max_pending), max_prompt_bytes_(max_prompt_bytes) {
    const auto limit = domain == Domain::ResidentChat && max_pending == 1 ? kMaxStageUserBytes : 1024;
    if (max_pending_ == 0 || max_pending_ > 64 ||
        max_prompt_bytes_ == 0 || max_prompt_bytes_ > limit) {
        throw std::invalid_argument("invalid inference queue limits");
    }
}

InferenceDispatchQueue::Submission InferenceDispatchQueue::submit(
    std::string_view prompt) {
    // The queue is an admission boundary, not a UTF-8 tokenizer or sanitizer.
    // The upstream protocol / conversation coordinator owns text validation.
    if (prompt.empty() || prompt.size() > max_prompt_bytes_ ||
        prompt.find('\0') != std::string_view::npos) {
        return {SubmitStatus::Invalid, 0};
    }
    Job job;
    job.prompt = std::string(prompt);
    return enqueue(std::move(job));
}

InferenceDispatchQueue::Submission InferenceDispatchQueue::submit_stage(
    std::string_view system, std::string_view user) {
    if (system.empty() || user.empty() || system.size() > kMaxStageSystemBytes ||
        user.size() > kMaxStageUserBytes || system.find('\0') != std::string_view::npos ||
        user.find('\0') != std::string_view::npos) {
        return {SubmitStatus::Invalid, 0};
    }
    Job job;
    job.prompt = std::string(user);
    job.system = std::string(system);
    job.kind = Job::Kind::Stage;
    return enqueue(std::move(job));
}

InferenceDispatchQueue::Submission InferenceDispatchQueue::submit_record(
    std::string_view user, std::string_view assistant, bool partial) {
    if (user.empty() || assistant.empty() || user.size() > 1024 || assistant.size() > 65536 ||
        user.find('\0') != std::string_view::npos || assistant.find('\0') != std::string_view::npos) {
        return {SubmitStatus::Invalid, 0};
    }
    Job job;
    job.prompt = std::string(user);
    job.system = std::string(assistant);
    job.kind = Job::Kind::Record;
    job.partial = partial;
    return enqueue(std::move(job));
}

InferenceDispatchQueue::Submission InferenceDispatchQueue::enqueue(Job job) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ != State::Open) return {SubmitStatus::Closed, 0};
    if (queue_.size() >= max_pending_) return {SubmitStatus::Full, 0};
    // Avoid silently recycling a job ID. Accepted IDs never wrap to zero.
    if (next_id_ == std::numeric_limits<std::uint64_t>::max()) {
        return {SubmitStatus::Closed, 0};
    }
    const std::uint64_t id = next_id_;
    job.id = id;
    queue_.push_back(std::move(job));
    ++next_id_;
    changed_.notify_all();
    return {SubmitStatus::Accepted, id};
}

InferenceDispatchQueue::TakeStatus InferenceDispatchQueue::wait_next(
    Job& result, std::chrono::milliseconds timeout) {
    if (timeout.count() < 0 || timeout > std::chrono::seconds(30)) {
        return TakeStatus::TimedOut;
    }
    std::unique_lock<std::mutex> lock(mutex_);
    if (inflight_id_ != 0) return TakeStatus::Busy;
    if (!changed_.wait_for(lock, timeout, [&] {
            return !queue_.empty() || state_ != State::Open;
        })) {
        return TakeStatus::TimedOut;
    }
    if (queue_.empty()) return TakeStatus::Stopped;
    // Only one worker can own a job. The queue does not run inference itself.
    result = std::move(queue_.front());
    inflight_id_ = result.id;
    queue_.pop_front();
    changed_.notify_all();
    return TakeStatus::Acquired;
}

bool InferenceDispatchQueue::finish(std::uint64_t job_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (job_id == 0 || inflight_id_ != job_id) return false;
    inflight_id_ = 0;
    changed_.notify_all();
    return true;
}

bool InferenceDispatchQueue::cancel_pending(std::uint64_t job_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (job_id == 0) return false;
    const auto it = std::find_if(queue_.begin(), queue_.end(),
                                 [job_id](const Job& job) { return job.id == job_id; });
    if (it == queue_.end()) return false;
    queue_.erase(it);
    changed_.notify_all();
    return true;
}

std::size_t InferenceDispatchQueue::request_stop(StopMode mode) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::size_t discarded = 0;
    if (mode == StopMode::DiscardPending) {
        state_ = State::Discarding;
        discarded = queue_.size();
        queue_.clear();
    } else if (state_ == State::Open) {
        state_ = State::Draining;
    }
    changed_.notify_all();
    return discarded;
}

bool InferenceDispatchQueue::wait_idle_for(std::chrono::milliseconds timeout) {
    if (timeout.count() < 0 || timeout > std::chrono::seconds(30)) return false;
    std::unique_lock<std::mutex> lock(mutex_);
    return changed_.wait_for(lock, timeout, [&] {
        return inflight_id_ == 0 && queue_.empty();
    });
}

std::size_t InferenceDispatchQueue::pending_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
}

bool InferenceDispatchQueue::has_inflight() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return inflight_id_ != 0;
}

bool InferenceDispatchQueue::is_closed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_ != State::Open;
}

} // namespace nanshe::core

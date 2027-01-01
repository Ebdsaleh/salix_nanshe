#include <core/InferenceDispatchQueue.h>

#include <algorithm>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Queue = nanshe::core::InferenceDispatchQueue;
using namespace std::chrono_literals;

void check(bool b, const char* reason) {
    if (!b) throw std::runtime_error(reason);
}

void test(const std::string& name) {
    Queue q;
    Queue::Job job{777, "unchanged"};
    if (name == "one_job") {
        auto sub = q.submit("Hello");
        check(sub.status == Queue::SubmitStatus::Accepted && sub.id != 0, "submit");
        check(q.wait_next(job, 0ms) == Queue::TakeStatus::Acquired &&
              job.id == sub.id && job.prompt == "Hello", "acquire");
        check(q.has_inflight() && q.pending_count() == 0, "ownership");
        check(q.finish(sub.id) && q.wait_idle_for(0ms), "finish");
    } else if (name == "fifo") {
        const auto a = q.submit("first"), b = q.submit("second");
        check(a.id != b.id, "id collision");
        check(q.wait_next(job, 0ms) == Queue::TakeStatus::Acquired &&
              job.prompt == "first", "FIFO first");
        check(q.finish(job.id), "finish first");
        check(q.wait_next(job, 0ms) == Queue::TakeStatus::Acquired &&
              job.prompt == "second", "FIFO second");
        check(q.finish(job.id), "finish second");
    } else if (name == "capacity") {
        Queue limited(1, 64);
        check(limited.submit("one").status == Queue::SubmitStatus::Accepted, "first");
        check(limited.submit("two").status == Queue::SubmitStatus::Full &&
              limited.pending_count() == 1, "backpressure");
        check(limited.wait_next(job, 0ms) == Queue::TakeStatus::Acquired, "acquire");
        check(limited.submit("three").status == Queue::SubmitStatus::Accepted,
              "inflight does not fill pending slots");
        check(limited.finish(job.id), "finish");
    } else if (name == "timeout") {
        check(q.wait_next(job, 0ms) == Queue::TakeStatus::TimedOut &&
              job.id == 777 && job.prompt == "unchanged", "timeout mutated output");
        check(q.wait_next(job, -1ms) == Queue::TakeStatus::TimedOut, "negative deadline");
        check(q.wait_next(job, 30001ms) == Queue::TakeStatus::TimedOut, "unbounded wait");
    } else if (name == "invalid_prompt") {
        check(q.submit("").status == Queue::SubmitStatus::Invalid, "empty");
        check(q.submit(std::string("x\0y", 3)).status == Queue::SubmitStatus::Invalid,
              "embedded zero");
        check(q.submit(std::string(1025, 'x')).status == Queue::SubmitStatus::Invalid,
              "oversize");
        check(q.pending_count() == 0, "invalid mutated queue");
    } else if (name == "stop_drain") {
        q.submit("one");q.submit("two");
        check(q.request_stop(Queue::StopMode::Drain) == 0 && q.is_closed(), "stop drain");
        check(q.submit("three").status == Queue::SubmitStatus::Closed, "accepted after stop");
        for (int i = 0; i < 2; ++i) {
            check(q.wait_next(job, 0ms) == Queue::TakeStatus::Acquired, "drain job");
            check(q.finish(job.id), "finish draining");
        }
        check(q.wait_next(job, 0ms) == Queue::TakeStatus::Stopped &&
              q.wait_idle_for(0ms), "drained shutdown");
    } else if (name == "stop_discard") {
        q.submit("one");q.submit("two");
        check(q.request_stop(Queue::StopMode::DiscardPending) == 2, "drop pending");
        check(q.pending_count() == 0 && q.is_closed() &&
              q.wait_next(job, 0ms) == Queue::TakeStatus::Stopped, "discarded state");
        check(q.request_stop(Queue::StopMode::DiscardPending) == 0, "idempotent");
    } else if (name == "stop_escalate") {
        q.submit("one");q.submit("two");
        check(q.request_stop(Queue::StopMode::Drain) == 0, "drain");
        check(q.request_stop(Queue::StopMode::DiscardPending) == 2, "escalate");
        check(q.request_stop(Queue::StopMode::Drain) == 0 &&
              q.wait_next(job, 0ms) == Queue::TakeStatus::Stopped, "downgraded");
    } else if (name == "cancel_pending") {
        auto first = q.submit("first"), second = q.submit("second");
        check(!q.cancel_pending(0) && !q.cancel_pending(50000), "unknown cancel");
        check(q.cancel_pending(second.id) && !q.cancel_pending(second.id), "cancel");
        check(q.pending_count() == 1 &&
              q.wait_next(job, 0ms) == Queue::TakeStatus::Acquired &&
              job.id == first.id && q.finish(first.id), "survivor");
    } else if (name == "single_inflight") {
        auto first = q.submit("one");q.submit("two");
        check(q.wait_next(job, 0ms) == Queue::TakeStatus::Acquired &&
              job.id == first.id, "start");
        Queue::Job sentinel{999, "keep"};
        check(q.wait_next(sentinel, 0ms) == Queue::TakeStatus::Busy &&
              sentinel.id == 999 && sentinel.prompt == "keep", "double worker");
        check(q.finish(job.id), "release");
        check(q.wait_next(sentinel, 0ms) == Queue::TakeStatus::Acquired &&
              sentinel.prompt == "two", "next");
        check(q.finish(sentinel.id), "finish");
    } else if (name == "wrong_completion") {
        auto s = q.submit("data");
        check(q.wait_next(job, 0ms) == Queue::TakeStatus::Acquired, "start");
        check(!q.finish(s.id + 1) && !q.finish(0) && q.has_inflight(), "wrong owner");
        check(q.finish(s.id) && !q.finish(s.id), "finish exactly once");
    } else if (name == "wake_on_submit") {
        auto waiter = std::async(std::launch::async, [&] {
            Queue::Job received;
            const auto status = q.wait_next(received, 1500ms);
            return std::make_pair(status, received);
        });
        const auto sub = q.submit("wake");
        check(waiter.wait_for(2s) == std::future_status::ready, "waiting worker hung");
        auto result = waiter.get();
        check(result.first == Queue::TakeStatus::Acquired &&
              result.second.id == sub.id && result.second.prompt == "wake", "no wake");
        check(q.finish(sub.id), "release");
    } else if (name == "wake_on_stop") {
        auto waiter = std::async(std::launch::async, [&] {
            Queue::Job received;
            return q.wait_next(received, 1500ms);
        });
        q.request_stop(Queue::StopMode::DiscardPending);
        check(waiter.wait_for(2s) == std::future_status::ready &&
              waiter.get() == Queue::TakeStatus::Stopped, "stop did not wake");
    } else if (name == "inflight_survives_stop") {
        auto s = q.submit("active");q.submit("queued");
        check(q.wait_next(job, 0ms) == Queue::TakeStatus::Acquired, "acquire");
        check(q.request_stop(Queue::StopMode::DiscardPending) == 1 &&
              q.has_inflight() && !q.wait_idle_for(0ms), "active cancelled unsafely");
        check(q.finish(s.id) && q.wait_idle_for(0ms), "active not drainable");
    } else if (name == "wait_idle") {
        q.submit("queued");
        check(!q.wait_idle_for(0ms), "pending not detected");
        check(q.wait_next(job, 0ms) == Queue::TakeStatus::Acquired, "acquire");
        check(!q.wait_idle_for(0ms), "active not detected");
        check(q.finish(job.id) && q.wait_idle_for(0ms), "idle completion");
        check(!q.wait_idle_for(-1ms) && !q.wait_idle_for(30001ms), "invalid timeout");
    } else if (name == "concurrent_submit") {
        Queue limited(64, 32);
        auto producer = [&limited](const char* prefix) {
            std::vector<std::uint64_t> ids;
            for (int i = 0; i < 16; ++i) {
                auto s = limited.submit(std::string(prefix) + std::to_string(i));
                if (s.status != Queue::SubmitStatus::Accepted) return ids;
                ids.push_back(s.id);
            }
            return ids;
        };
        auto a = std::async(std::launch::async, producer, "A");
        auto b = std::async(std::launch::async, producer, "B");
        auto ai = a.get(), bi = b.get();
        ai.insert(ai.end(), bi.begin(), bi.end());
        std::sort(ai.begin(), ai.end());
        check(ai.size() == 32 && std::adjacent_find(ai.begin(), ai.end()) == ai.end() &&
              limited.pending_count() == 32, "duplicate or dropped jobs");
    } else if (name == "invalid_limits") {
        bool rejected = false;
        try { Queue bad(0, 10); (void)bad; }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "zero cap");
        rejected = false;
        try { Queue bad(65, 10); (void)bad; }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "unbounded cap");
        rejected = false;
        try { Queue bad(1, 1025); (void)bad; }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "large prompt cap");
    } else {
        throw std::invalid_argument("unknown scenario");
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        test(argv[1]);
        std::cout << "PASS: " << argv[1] << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << argv[1] << ": " << e.what() << '\n';
        return 1;
    }
}

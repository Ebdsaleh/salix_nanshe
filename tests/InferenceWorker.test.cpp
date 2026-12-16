#include <core/InferenceWorker.h>
#include <chrono>
#include <condition_variable>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

using namespace std::chrono_literals;
namespace {
using Worker = nanshe::core::InferenceWorker;
using Queue = nanshe::core::InferenceDispatchQueue;
struct State {
    std::mutex mutex;
    std::condition_variable cv;
    bool entered = false;
    bool release = false;
    int calls = 0;
    int destructed = 0;
};
class Fake final : public nanshe::core::IEngine {
public:
    Fake(std::shared_ptr<State> state, bool block = false,
         bool fail = false, bool typed = false)
      : state_(std::move(state)), block_(block), fail_(fail), typed_(typed) {}
    ~Fake() override { ++state_->destructed; }
    bool load_model_asset(const std::string&) override { return false; }
    void unload_model_asset() override {}
    std::string predict_next_sequence(const std::string& input) override {
        std::unique_lock<std::mutex> lock(state_->mutex);
        ++state_->calls;
        state_->entered = true;
        state_->cv.notify_all();
        if (block_) state_->cv.wait(lock, [&] { return state_->release; });
        if (typed_) throw nanshe::core::InferenceFailure(
            nanshe::core::InferenceFailureCode::ContextLimit);
        if (fail_) throw std::runtime_error("private failure");
        return "reply:" + input;
    }
    std::size_t get_memory_footprint() const override { return 0; }
    void clear_compute_state() override {}
private:
    std::shared_ptr<State> state_;
    bool block_;
    bool fail_;
    bool typed_;
};
void require(bool ok, const char* error) {
    if (!ok) throw std::runtime_error(error);
}
void await_enter(const std::shared_ptr<State>& state) {
    std::unique_lock<std::mutex> lock(state->mutex);
    require(state->cv.wait_for(lock, 2s, [&]{ return state->entered; }), "worker did not enter");
}
void release(const std::shared_ptr<State>& state) {
    { std::lock_guard<std::mutex> lock(state->mutex); state->release = true; }
    state->cv.notify_all();
}
Worker::Result get(Worker::Ticket ticket) {
    require(ticket.status == Queue::SubmitStatus::Accepted && ticket.id != 0 &&
            ticket.result.valid() && ticket.result.wait_for(2s) == std::future_status::ready,
            "accepted job did not complete");
    return ticket.result.get();
}
void test(const std::string& name) {
    auto state = std::make_shared<State>();
    if (name == "null_engine") {
        bool rejected = false;
        try { Worker worker(nullptr); } catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "null ownership accepted");
    } else if (name == "one_job") {
        Worker worker(std::make_unique<Fake>(state));
        auto result = get(worker.submit("hi"));
        require(result.code == Worker::ResultCode::Completed && result.text == "reply:hi", "reply");
        worker.stop_and_join(Queue::StopMode::Drain);
        require(worker.is_closed(), "stop");
    } else if (name == "fifo") {
        Worker worker(std::make_unique<Fake>(state));
        auto a = worker.submit("a"), b = worker.submit("b");
        require(get(a).text == "reply:a" && get(b).text == "reply:b", "order");
    } else if (name == "backend_failure") {
        Worker worker(std::make_unique<Fake>(state, false, true));
        auto r = get(worker.submit("secret"));
        require(r.code == Worker::ResultCode::Failed && r.text.empty(), "backend detail leaked");
    } else if (name == "typed_failure_sanitized") {
        Worker worker(std::make_unique<Fake>(state, false, false, true));
        auto result = get(worker.submit("bounded"));
        require(result.code == Worker::ResultCode::Failed &&
                result.text.empty() &&
                result.failure == nanshe::core::InferenceFailureCode::ContextLimit,
                "typed failure not sanitized");
    } else if (name == "invalid_prompt") {
        Worker worker(std::make_unique<Fake>(state));
        require(worker.submit("").status == Queue::SubmitStatus::Invalid &&
                worker.submit(std::string(1025, 'x')).status == Queue::SubmitStatus::Invalid,
                "invalid prompt accepted");
    } else if (name == "full_pending") {
        Worker worker(std::make_unique<Fake>(state,true),1);
        auto a=worker.submit("block"); await_enter(state);
        auto b=worker.submit("pending");
        require(worker.submit("overflow").status == Queue::SubmitStatus::Full, "overfull accepted");
        release(state);
        require(get(a).code == Worker::ResultCode::Completed &&
                get(b).code == Worker::ResultCode::Completed, "pending lost");
    } else if (name == "cancel_queued") {
        Worker worker(std::make_unique<Fake>(state,true));
        auto a=worker.submit("active"); await_enter(state);
        auto b=worker.submit("pending");
        require(worker.cancel_pending(b.id) && !worker.cancel_pending(b.id) &&
                !worker.cancel_pending(a.id), "cancel semantics");
        auto result=get(b);
        require(result.code == Worker::ResultCode::Cancelled, "cancel result");
        release(state);
        require(get(a).code == Worker::ResultCode::Completed, "active lost");
    } else if (name == "stop_discard") {
        Worker worker(std::make_unique<Fake>(state,true));
        auto a=worker.submit("active"); await_enter(state);
        auto b=worker.submit("queued");
        require(worker.request_stop(Queue::StopMode::DiscardPending)==1 &&
                worker.is_closed(), "stop discard");
        release(state);
        worker.stop_and_join(Queue::StopMode::DiscardPending);
        require(get(a).code == Worker::ResultCode::Completed &&
                get(b).code == Worker::ResultCode::Cancelled, "discard outcome");
    } else if (name == "stop_drain") {
        Worker worker(std::make_unique<Fake>(state,true));
        auto a=worker.submit("active"); await_enter(state);
        auto b=worker.submit("queued");
        worker.request_stop(Queue::StopMode::Drain);
        require(worker.submit("late").status == Queue::SubmitStatus::Closed, "late accepted");
        release(state);worker.stop_and_join(Queue::StopMode::Drain);
        require(get(a).code==Worker::ResultCode::Completed &&
                get(b).code==Worker::ResultCode::Completed, "drain failed");
    } else if (name == "lifetime") {
        { Worker worker(std::make_unique<Fake>(state));
          require(get(worker.submit("hello")).code==Worker::ResultCode::Completed, "execute"); }
        require(state->destructed==1, "engine ownership leak");
    } else if (name == "stop_empty") {
        Worker worker(std::make_unique<Fake>(state));
        worker.stop_and_join(Queue::StopMode::DiscardPending);
        require(worker.is_closed() && worker.submit("no").status==Queue::SubmitStatus::Closed,
                "closed not enforced");
        worker.stop_and_join(Queue::StopMode::DiscardPending);
    } else if (name == "inflight_finish_before_engine_destroy") {
        auto worker=std::make_unique<Worker>(std::make_unique<Fake>(state,true));
        auto ticket=worker->submit("busy");await_enter(state);
        auto ending=std::async(std::launch::async,[&] { worker->stop_and_join(Queue::StopMode::DiscardPending); });
        require(ending.wait_for(30ms)==std::future_status::timeout && state->destructed==0,
                "engine destroyed with active worker");
        release(state);
        require(ending.wait_for(2s)==std::future_status::ready, "join blocked");
        ending.get();require(get(ticket).code==Worker::ResultCode::Completed, "inflight lost");
        worker.reset();require(state->destructed==1, "late destructor");
    } else if (name == "failed_then_next") {
        Worker worker(std::make_unique<Fake>(state, false, true));
        const auto a = worker.submit("first"), b = worker.submit("second");
        require(get(a).code == Worker::ResultCode::Failed &&
                get(b).code == Worker::ResultCode::Failed, "failure wedged worker");
        worker.stop_and_join(Queue::StopMode::Drain);
        require(state->calls == 2, "worker didn't continue");
    } else if (name == "future_outlives_worker") {
        Worker::Ticket ticket;
        { Worker worker(std::make_unique<Fake>(state));
          ticket = worker.submit("retained");
          require(get(ticket).code == Worker::ResultCode::Completed, "complete"); }
        require(ticket.result.get().text == "reply:retained" &&
                state->destructed == 1, "future invalid after worker destruction");
    } else if (name == "queued_cancel_on_destruct") {
        Worker::Ticket queued;
        { auto worker = std::make_unique<Worker>(std::make_unique<Fake>(state, true));
          const auto active = worker->submit("active"); await_enter(state);
          queued = worker->submit("queued");
          auto stopping = std::async(std::launch::async,[&]{ worker.reset(); });
          require(stopping.wait_for(30ms) == std::future_status::timeout,
                  "active engine destroyed before decode returns");
          release(state);
          require(stopping.wait_for(2s) == std::future_status::ready, "destruction hung");
          stopping.get();
          require(get(active).code == Worker::ResultCode::Completed, "active failed");
        }
        require(get(queued).code == Worker::ResultCode::Cancelled, "queued not cancelled");
    } else if (name == "invalid_limits") {
        bool bad = false;
        try { Worker worker(std::make_unique<Fake>(state), 0); }
        catch (const std::invalid_argument&) { bad = true; }
        require(bad, "zero queue accepted");
        require(state->destructed == 1, "rejected worker leaked engine");
    } else {
        throw std::invalid_argument("unknown scenario");
    }
}
}
int main(int argc,char** argv){if(argc!=2)return 2;try{test(argv[1]);std::cout<<"PASS: "<<argv[1]<<'\n';return 0;}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}}

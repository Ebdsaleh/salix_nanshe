// NANSHE-NSH2 Phase A (DOT R10): deterministic cancellation of a request that the worker has
// already taken from the queue but not yet started. The REAL InferenceWorker runs with a
// scripted typed engine. Two bounded barriers force each ordering on purpose:
//   barrier 1  the worker's test observer, just after the queue hands the job over and before
//              the worker records it as Running (outside every lock);
//   barrier 2  the scripted engine's entry, so "a cancelled engine call" is distinguishable
//              from "no engine call".
// Every wait is bounded by a watchdog; teardown releases both barriers before joining. There
// are no timing sleeps: a case either reaches its barrier or fails.
#include <core/InferenceWorker.h>
#include <core/ITypedEngine.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace nanshe::core {
// The only definition of the worker's test-access class: it exists in this test alone.
class InferenceWorkerTestAccess {
public:
    static std::unique_ptr<InferenceWorker> make(std::unique_ptr<IEngine> engine, std::size_t max_pending,
                                                 std::size_t max_prompt_bytes, const WorkerTestObservers& o) {
        return std::unique_ptr<InferenceWorker>(new InferenceWorker(std::move(engine), max_pending, max_prompt_bytes, o));
    }
};
} // namespace nanshe::core

using namespace nanshe::core;
using W = InferenceWorker;
using CR = InferenceWorker::CancelResult;
using FO = InferenceWorker::FinalOutcome;
using RP = InferenceWorker::RequestPhase;

static_assert(noexcept(std::declval<WorkerTestObservers::Observer>()(nullptr, 0)),
              "worker test observers must be noexcept");

namespace {
using Clock = std::chrono::steady_clock;
constexpr auto kBound = std::chrono::seconds(5);   // watchdog for every wait in this file

// One bounded, one-shot barrier. hold() blocks the calling thread until release() or the
// watchdog; reached() lets the test wait for the holder. release_all() opens it for good.
class Barrier {
public:
    explicit Barrier(std::chrono::milliseconds watchdog = std::chrono::duration_cast<std::chrono::milliseconds>(kBound))
        : watchdog_(watchdog) {}
    void arm() { std::lock_guard<std::mutex> l(m_); armed_ = true; reached_ = false; released_ = false; }
    // Called by the held thread. Never throws.
    void hold(std::uint64_t id) noexcept {
        try {
            std::unique_lock<std::mutex> l(m_);
            if (!armed_ || open_) return;
            armed_ = false;
            reached_ = true;
            held_id_ = id;
            cv_.notify_all();
            if (!cv_.wait_for(l, watchdog_, [&] { return released_ || open_; })) watchdog_fired_ = true;
        } catch (...) {
            fault_ = true;   // contained: the worker thread continues
        }
    }
    bool wait_reached() {
        std::unique_lock<std::mutex> l(m_);
        return cv_.wait_for(l, kBound, [&] { return reached_; });
    }
    void release() { std::lock_guard<std::mutex> l(m_); released_ = true; cv_.notify_all(); }
    void release_all() { std::lock_guard<std::mutex> l(m_); open_ = true; armed_ = false; cv_.notify_all(); }
    std::uint64_t held_id() { std::lock_guard<std::mutex> l(m_); return held_id_; }
    bool watchdog_fired() { std::lock_guard<std::mutex> l(m_); return watchdog_fired_; }
    bool fault() { std::lock_guard<std::mutex> l(m_); return fault_; }
private:
    std::mutex m_;
    std::condition_variable cv_;
    std::chrono::milliseconds watchdog_;
    bool armed_ = false, reached_ = false, released_ = false, open_ = false;
    bool watchdog_fired_ = false, fault_ = false;
    std::uint64_t held_id_ = 0;
};

// Scripted typed engine. Behaviour by prompt prefix:
//   "obey"    Completed, unless the request's cancel flag is set at entry: then Cancelled.
//   "ignore"  Completed even if the flag is set (completion wins).
// Completed turns commit one history entry, like the conversation engine; Cancelled never does.
struct EngineState {
    std::mutex m;
    int calls = 0;
    int history = 0;
    std::vector<std::string> prompts;
};
struct Engine final : IEngine, ITypedEngine {
    std::shared_ptr<EngineState> s;
    Barrier* entry = nullptr;   // barrier 2
    Engine(std::shared_ptr<EngineState> state, Barrier* gate) : s(std::move(state)), entry(gate) {}
    bool load_model_asset(const std::string&) override { return true; }
    void unload_model_asset() override {}
    std::string predict_next_sequence(const std::string&) override { return "legacy"; }
    std::size_t get_memory_footprint() const override { return 0; }
    void clear_compute_state() override {}
    ModelResidency residency() const noexcept override {
        ModelResidency r;
        r.reported = true; r.loaded = true; r.load_serial = 1; r.unload_count = 0; r.model = this;
        return r;
    }
    GenerationResult generate_turn(std::string_view prompt, const TypedTurnOptions& o) override {
        { std::lock_guard<std::mutex> l(s->m); ++s->calls; s->prompts.emplace_back(prompt); }
        if (entry) entry->hold(0);
        GenerationResult g;
        g.intent = o.intent;
        const std::string p(prompt);
        const bool flagged = o.cancel && o.cancel->load();
        if (p.rfind("obey", 0) == 0 && flagged) {
            g.outcome = TurnOutcome::Cancelled; g.stop = StopReason::Cancelled; g.check = StructureCheck::NotRun;
            return g;
        }
        g.outcome = TurnOutcome::Completed; g.stop = StopReason::ModelEog; g.check = StructureCheck::NotApplicable;
        g.body = "done"; g.counters.sampled = g.counters.accepted = g.counters.emitted = 1; g.counters.body_bytes = 4;
        g.history_committed = true;
        { std::lock_guard<std::mutex> l(s->m); ++s->history; }
        return g;
    }
    bool record_turn(std::string_view, std::string_view, bool) override { return true; }
};

// Seam context: barrier 1 plus the retirement record kept by the after_retire observer.
struct Seam {
    Barrier acquire;
    std::mutex m;
    std::condition_variable cv;
    std::vector<std::uint64_t> acquired;
    std::set<std::uint64_t> retired;
    std::set<std::uint64_t> inflight_at_retire;   // ids whose retirement still saw a busy slot
    std::atomic<W*> worker{nullptr};
    bool fault = false;
    explicit Seam(std::chrono::milliseconds watchdog) : acquire(watchdog) {}
    static void on_acquire(void* c, std::uint64_t id) noexcept {
        auto* self = static_cast<Seam*>(c);
        try { std::lock_guard<std::mutex> l(self->m); self->acquired.push_back(id); } catch (...) { self->fault = true; }
        self->acquire.hold(id);
    }
    static void on_retire(void* c, std::uint64_t id) noexcept {
        auto* self = static_cast<Seam*>(c);
        try {
            W* w = self->worker.load();
            const bool busy = w && w->has_inflight();
            std::lock_guard<std::mutex> l(self->m);
            self->retired.insert(id);
            if (busy) self->inflight_at_retire.insert(id);
            self->cv.notify_all();
        } catch (...) { self->fault = true; }
    }
    bool wait_retired(std::uint64_t id) {
        std::unique_lock<std::mutex> l(m);
        return cv.wait_for(l, kBound, [&] { return retired.count(id) != 0; });
    }
    bool was_acquired(std::uint64_t id) {
        std::lock_guard<std::mutex> l(m);
        for (auto a : acquired) if (a == id) return true;
        return false;
    }
};

struct Rig {
    std::shared_ptr<EngineState> es = std::make_shared<EngineState>();
    Barrier entry;
    Seam seam;
    Engine* engine = nullptr;
    std::unique_ptr<W> w;
    explicit Rig(std::chrono::milliseconds watchdog = std::chrono::duration_cast<std::chrono::milliseconds>(kBound))
        : seam(watchdog) {
        auto e = std::make_unique<Engine>(es, &entry);
        engine = e.get();
        WorkerTestObservers o;
        o.context = &seam;
        o.after_acquire = &Seam::on_acquire;
        o.after_retire = &Seam::on_retire;
        w = InferenceWorkerTestAccess::make(std::move(e), 4, 1024, o);
        seam.worker.store(w.get());
    }
    ~Rig() { teardown(); }
    void teardown() {
        if (!w) return;
        seam.acquire.release_all();   // never join while a barrier still holds the worker
        entry.release_all();
        w->stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
        w.reset();
    }
    W::Ticket submit(const std::string& p) {
        W::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::QuickChat;
        return w->submit(p, o);
    }
    int calls() { std::lock_guard<std::mutex> l(es->m); return es->calls; }
    int history() { std::lock_guard<std::mutex> l(es->m); return es->history; }
};

bool say(bool ok, const std::string& what) { if (!ok) std::cerr << "FAILED: " << what << "\n"; return ok; }
bool ready(const std::shared_future<W::Result>& f) { return f.wait_for(kBound) == std::future_status::ready; }
bool st(const W& w, const W::Ticket& t, RP phase, bool requested, FO outcome) {
    const auto x = w.status(t);
    const bool ok = x.phase == phase && x.cancel_requested == requested && x.outcome == outcome;
    if (!ok)
        std::cerr << "status " << request_phase_name(x.phase) << " requested=" << x.cancel_requested << " outcome="
                  << final_outcome_name(x.outcome) << "; wanted " << request_phase_name(phase) << " " << requested << " "
                  << final_outcome_name(outcome) << "\n";
    return ok;
}
bool same_residency(const ModelResidency& a, const ModelResidency& b) {
    return a.reported && b.reported && a.loaded && b.loaded && a.model == b.model &&
           a.load_serial == b.load_serial && a.unload_count == b.unload_count;
}
bool clean(Rig& r) {
    return say(!r.seam.acquire.watchdog_fired() && !r.entry.watchdog_fired(), "no watchdog fired") &&
           say(!r.seam.acquire.fault() && !r.entry.fault() && !r.seam.fault, "no contained fault");
}

using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };
std::vector<Case> cases() { return {
    // The R10 gap: cancel lands after dequeue and before the engine starts.
    {"ps01_cancel_after_dequeue_before_engine", [] {
        Rig r;
        const auto before = r.w->model_residency();
        r.seam.acquire.arm();
        const auto a = r.submit("obey a");
        if (!say(r.seam.acquire.wait_reached(), "A reached barrier 1")) return false;
        bool ok = say(r.seam.acquire.held_id() == a.id, "barrier holds A") &&
                  st(*r.w, a, RP::Queued, false, FO::None) &&
                  say(r.w->cancel(a) == CR::CancelRequested, "dequeued job: queue removal fails, flag installed") &&
                  say(r.calls() == 0, "zero engine calls while held") &&
                  st(*r.w, a, RP::Queued, true, FO::None);
        r.seam.acquire.release();
        ok = say(ready(a.result), "A settles") && ok;
        const auto ra = a.result.get();
        ok = say(ra.code == W::ResultCode::Cancelled && !ra.has_typed && ra.text.empty(), "one untyped Cancelled result") &&
             say(r.calls() == 0, "engine never called for A") &&
             say(r.seam.wait_retired(a.id), "A actually retired from the queue") &&
             say(r.seam.inflight_at_retire.count(a.id) == 0, "no in-flight slot after A's retirement") &&
             st(*r.w, a, RP::Finished, true, FO::Cancelled) &&
             say(r.w->status(a).outcome_retained, "terminal record retained with the cancel flag") &&
             say(r.history() == 0, "no history change") && ok;
        const auto b = r.submit("obey b");
        ok = say(ready(b.result), "B settles") && ok;
        const auto rb = b.result.get();
        ok = say(rb.has_typed && rb.typed.outcome == TurnOutcome::Completed && rb.text == "done", "B completes unaffected") &&
             say(r.calls() == 1, "B ran exactly once") &&
             st(*r.w, b, RP::Finished, false, FO::Completed) &&
             say(r.seam.wait_retired(b.id), "B retired") &&
             say(r.history() == 1, "only B committed history") &&
             say(same_residency(before, r.w->model_residency()), "same resident model throughout") &&
             clean(r) && ok;
        return ok; }},

    // Control: genuinely queued behind a held job, removal before pickup.
    {"ps02_queued_cancel_before_pickup", [] {
        Rig r;
        r.seam.acquire.arm();
        const auto a = r.submit("obey a");
        if (!say(r.seam.acquire.wait_reached(), "A reached barrier 1")) return false;
        const auto b = r.submit("obey b");
        bool ok = say(r.w->cancel(b) == CR::CancelledBeforeStart, "queued B removed before pickup") &&
                  say(ready(b.result) && b.result.get().code == W::ResultCode::Cancelled, "B settled Cancelled at once") &&
                  st(*r.w, b, RP::Finished, true, FO::Cancelled);
        r.seam.acquire.release();
        ok = say(ready(a.result) && a.result.get().typed.outcome == TurnOutcome::Completed, "A completes") &&
             say(r.seam.wait_retired(a.id), "A retired") &&
             say(!r.seam.was_acquired(b.id), "B was never handed to the worker") &&
             say(r.calls() == 1, "one engine call (A)") && clean(r) && ok;
        return ok; }},

    // Control: barrier 1 without a cancel reaches the engine normally.
    {"ps03_no_cancel_entry_control", [] {
        Rig r;
        r.seam.acquire.arm();
        const auto a = r.submit("obey a");
        if (!say(r.seam.acquire.wait_reached(), "A reached barrier 1")) return false;
        bool ok = say(r.calls() == 0, "not started while held");
        r.seam.acquire.release();
        ok = say(ready(a.result) && a.result.get().typed.outcome == TurnOutcome::Completed, "A completes") &&
             say(r.calls() == 1, "exactly one engine call") &&
             st(*r.w, a, RP::Finished, false, FO::Completed) &&
             say(r.seam.wait_retired(a.id), "A retired") && clean(r) && ok;
        return ok; }},

    // Control: barrier 2 (engine entry). A cancelled engine call is one call, not zero.
    {"ps04_engine_entry_cancel_is_one_call", [] {
        Rig r;
        r.entry.arm();
        const auto a = r.submit("obey a");
        if (!say(r.entry.wait_reached(), "A reached the engine entry")) return false;
        bool ok = say(r.calls() == 1, "engine entered once") &&
                  st(*r.w, a, RP::Running, false, FO::None) &&
                  say(r.w->cancel(a) == CR::CancelRequested, "running typed job: flag installed");
        r.entry.release();
        ok = say(ready(a.result), "A settles") && ok;
        const auto ra = a.result.get();
        ok = say(ra.has_typed && ra.typed.outcome == TurnOutcome::Cancelled, "typed Cancelled from the engine") &&
             say(r.calls() == 1, "still exactly one call") &&
             st(*r.w, a, RP::Finished, true, FO::Cancelled) &&
             say(r.seam.wait_retired(a.id), "A retired") &&
             say(r.history() == 0, "no history change") && clean(r) && ok;
        return ok; }},

    {"ps05_duplicate_cancel_before_start", [] {
        Rig r;
        r.seam.acquire.arm();
        const auto a = r.submit("obey a");
        if (!say(r.seam.acquire.wait_reached(), "A reached barrier 1")) return false;
        bool ok = say(r.w->cancel(a) == CR::CancelRequested, "first cancel") &&
                  say(r.w->cancel(a) == CR::AlreadyRequested, "second cancel changes nothing") &&
                  say(r.w->cancel(r.w->instance(), a.id) == CR::AlreadyRequested, "explicit form, same answer");
        r.seam.acquire.release();
        ok = say(ready(a.result) && a.result.get().code == W::ResultCode::Cancelled, "Cancelled") &&
             say(r.calls() == 0, "zero engine calls") &&
             st(*r.w, a, RP::Finished, true, FO::Cancelled) && clean(r) && ok;
        return ok; }},

    {"ps06_concurrent_cancel_before_start", [] {
        Rig r;
        r.seam.acquire.arm();
        const auto a = r.submit("obey a");
        if (!say(r.seam.acquire.wait_reached(), "A reached barrier 1")) return false;
        constexpr int n = 8;
        std::mutex m; std::condition_variable cv; bool go = false; int waiting = 0;
        std::vector<CR> got(n, CR::UnknownRequest);
        std::vector<std::thread> actors;
        for (int i = 0; i < n; ++i)
            actors.emplace_back([&, i] {
                { std::unique_lock<std::mutex> l(m); ++waiting; cv.notify_all(); cv.wait(l, [&] { return go; }); }
                got[static_cast<std::size_t>(i)] = r.w->cancel(a);
            });
        { std::unique_lock<std::mutex> l(m); cv.wait_for(l, kBound, [&] { return waiting == n; }); go = true; cv.notify_all(); }
        for (auto& t : actors) t.join();
        int requested = 0, already = 0;
        for (auto c : got) { if (c == CR::CancelRequested) ++requested; else if (c == CR::AlreadyRequested) ++already; }
        bool ok = say(requested == 1 && already == n - 1, "exactly one CancelRequested, the rest AlreadyRequested") &&
                  say(r.calls() == 0, "zero engine calls while held");
        r.seam.acquire.release();
        ok = say(ready(a.result) && a.result.get().code == W::ResultCode::Cancelled, "Cancelled") &&
             say(r.calls() == 0, "engine never called") && clean(r) && ok;
        return ok; }},

    // Late: completion and retirement first, cancel afterwards.
    {"ps07_late_cancel_after_completion", [] {
        Rig r;
        const auto a = r.submit("obey a");
        bool ok = say(ready(a.result) && a.result.get().typed.outcome == TurnOutcome::Completed, "A completes") &&
                  say(r.seam.wait_retired(a.id), "A retired") &&
                  say(r.w->cancel(a) == CR::AlreadyFinished, "late cancel is AlreadyFinished") &&
                  st(*r.w, a, RP::Finished, false, FO::Completed) &&
                  say(r.history() == 1, "history unchanged by the late cancel") && clean(r);
        return ok; }},

    // Flag installed at engine entry, then normal completion wins.
    {"ps08_flag_installed_then_completion_wins", [] {
        Rig r;
        r.entry.arm();
        const auto a = r.submit("ignore a");
        if (!say(r.entry.wait_reached(), "A reached the engine entry")) return false;
        bool ok = say(r.w->cancel(a) == CR::CancelRequested, "flag installed");
        r.entry.release();
        ok = say(ready(a.result) && a.result.get().typed.outcome == TurnOutcome::Completed, "completion wins") &&
             st(*r.w, a, RP::Finished, true, FO::Completed) &&
             say(r.seam.wait_retired(a.id), "A retired") &&
             say(r.history() == 1, "the completed turn committed its history") && clean(r) && ok;
        return ok; }},

    // Wrong and stale controls at the pre-start point never touch A.
    {"ps09_wrong_and_stale_controls_before_start", [] {
        Rig r;
        Rig other;
        r.seam.acquire.arm();
        const auto a = r.submit("obey a");
        if (!say(r.seam.acquire.wait_reached(), "A reached barrier 1")) return false;
        bool ok = say(r.w->cancel(other.w->instance(), a.id) == CR::WrongInstance, "another worker's instance") &&
                  say(r.w->cancel(r.w->instance(), a.id + 7) == CR::UnknownRequest, "never-issued id") &&
                  say(r.w->cancel(r.w->instance(), 0) == CR::UnknownRequest, "id 0") &&
                  st(*r.w, a, RP::Queued, false, FO::None);
        r.seam.acquire.release();
        ok = say(ready(a.result) && a.result.get().typed.outcome == TurnOutcome::Completed, "A unaffected, completes") &&
             st(*r.w, a, RP::Finished, false, FO::Completed) && clean(r) && ok;
        return ok; }},

    // The public constructor installs nothing, and production behaviour is unchanged.
    {"ps10_seam_empty_by_default", [] {
        auto es = std::make_shared<EngineState>();
        W w(std::make_unique<Engine>(es, nullptr), 4, 1024);
        W::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::QuickChat;
        const auto a = w.submit("obey a", o);
        const bool ok = say(ready(a.result) && a.result.get().typed.outcome == TurnOutcome::Completed, "completes") &&
                        say(w.cancel(a) == CR::AlreadyFinished, "ordinary API") &&
                        st(w, a, RP::Finished, false, FO::Completed);
        w.stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
        return ok; }},

    // Teardown with a job still held at barrier 1 releases it before joining.
    {"ps11_teardown_releases_held_barrier", [] {
        auto r = std::make_unique<Rig>();
        r->seam.acquire.arm();
        const auto a = r->submit("obey a");
        if (!say(r->seam.acquire.wait_reached(), "A reached barrier 1")) return false;
        r->teardown();
        const bool ok = say(a.result.wait_for(std::chrono::seconds(0)) == std::future_status::ready, "A settled by teardown") &&
                        say(!r->seam.acquire.watchdog_fired(), "released by teardown, not by the watchdog");
        r.reset();
        return ok; }},

    // The barrier's own watchdog bounds a fixture that forgets to release.
    {"ps12_watchdog_bounds_unreleased_barrier", [] {
        Rig r(std::chrono::milliseconds(250));
        r.seam.acquire.arm();
        const auto a = r.submit("obey a");
        if (!say(r.seam.acquire.wait_reached(), "A reached barrier 1")) return false;
        const bool ok = say(ready(a.result) && a.result.get().typed.outcome == TurnOutcome::Completed, "worker continued") &&
                        say(r.seam.acquire.watchdog_fired(), "watchdog, not a hang, ended the wait");
        return ok; }},
}; }
} // namespace

int main(int argc, char** argv) {
    const auto all = cases();
    int failed = 0, ran = 0;
    for (const auto& c : all) {
        if (argc == 2 && std::string(argv[1]) != c.name) continue;
        ++ran;
        const bool ok = c.fn();
        std::cout << (ok ? "PASS " : "FAIL ") << c.name << "\n";
        if (!ok) ++failed;
    }
    if (ran == 0) { std::cerr << "unknown case\n"; return 2; }
    return failed ? 1 : 0;
}

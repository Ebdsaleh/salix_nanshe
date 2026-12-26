// NANSHE-INTERRUPTIBLE-INFERENCE-M01: request-scoped cancellation through the REAL worker.
// Deterministic: a scripted typed engine that signals when it is decoding and only finishes
// when the test allows it, so every stage and race is reached on purpose, not by timing luck.
#include <core/InferenceWorker.h>
#include <core/ITypedEngine.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace nanshe::core;
using W = InferenceWorker;
using CR = InferenceWorker::CancelResult;
using FO = InferenceWorker::FinalOutcome;
using RP = InferenceWorker::RequestPhase;

namespace {
struct Shared {
    std::mutex m;
    std::condition_variable cv;
    int decoding = 0;          // engine turns that have emitted their first token
    bool allow_finish = false; // "hold"/"race" turns finish only after this
    int loads = 1, unloads = 0;
    int turns = 0;
};

// Prompt selects the behaviour:
//   "fast ..."   Completed at once, body "done".
//   "hold ..."   emits t0 t1 ... one token per ms until cancelled (Cancelled, exact prefix) or
//                allow_finish (Completed). Signals `decoding` after its first token.
//   "race ..."   signals, waits for allow_finish, then returns Completed even if the flag was
//                set meanwhile (the final token had already been produced).
//   "press N"    calls the pressure hook before each token; Partial(resource-pressure) when it
//                says so, else N tokens and Completed.
struct Engine final : IEngine, ITypedEngine {
    std::shared_ptr<Shared> s;
    explicit Engine(std::shared_ptr<Shared> sh) : s(std::move(sh)) {}
    bool load_model_asset(const std::string&) override { std::lock_guard<std::mutex> l(s->m); ++s->loads; return true; }
    void unload_model_asset() override { std::lock_guard<std::mutex> l(s->m); ++s->unloads; }
    std::string predict_next_sequence(const std::string&) override { return "legacy"; }
    std::size_t get_memory_footprint() const override { return 0; }
    void clear_compute_state() override {}
    ModelResidency residency() const noexcept override {
        std::lock_guard<std::mutex> l(s->m);
        ModelResidency r;
        r.reported = true;
        r.loaded = s->unloads == 0;
        r.load_serial = static_cast<std::uint64_t>(s->loads);
        r.unload_count = static_cast<std::uint64_t>(s->unloads);
        r.model = this;
        return r;
    }
    GenerationResult generate_turn(std::string_view prompt, const TypedTurnOptions& o) override {
        { std::lock_guard<std::mutex> l(s->m); ++s->turns; }
        GenerationResult g;
        g.intent = o.intent;
        const std::string p(prompt);
        auto token = [&](std::uint32_t i) {
            g.body += "t" + std::to_string(i) + " ";
            ++g.counters.sampled; ++g.counters.accepted; ++g.counters.emitted;
            g.counters.body_bytes = g.body.size();
        };
        auto finish = [&](TurnOutcome out, StopReason why) { g.outcome = out; g.stop = why; return g; };
        if (p.rfind("fast", 0) == 0) { g.body = "done"; g.counters.body_bytes = 4; return finish(TurnOutcome::Completed, StopReason::ModelEog); }
        if (p.rfind("press", 0) == 0) {
            const std::uint32_t n = static_cast<std::uint32_t>(std::stoul(p.substr(6)));
            for (std::uint32_t i = 0; i < n; ++i) {
                if (o.cancel && o.cancel->load()) return finish(TurnOutcome::Cancelled, StopReason::Cancelled);
                if (o.pressure && *o.pressure && (*o.pressure)()) return finish(TurnOutcome::Partial, StopReason::ResourcePressure);
                token(i);
            }
            return finish(TurnOutcome::Completed, StopReason::ModelEog);
        }
        const bool race = p.rfind("race", 0) == 0;
        for (std::uint32_t i = 0;; ++i) {
            if (!race && o.cancel && o.cancel->load()) return finish(TurnOutcome::Cancelled, StopReason::Cancelled);
            token(i);
            std::unique_lock<std::mutex> l(s->m);
            if (i == 0) { ++s->decoding; s->cv.notify_all(); }
            if (s->allow_finish) return finish(TurnOutcome::Completed, StopReason::ModelEog);
            if (race) { s->cv.wait(l, [&] { return s->allow_finish; }); return finish(TurnOutcome::Completed, StopReason::ModelEog); }
            s->cv.wait_for(l, std::chrono::milliseconds(1));
            if (i > 100000) return finish(TurnOutcome::Failed, StopReason::DecodeError);   // never: bounded safety net
        }
    }
    bool record_turn(std::string_view, std::string_view, bool) override { return true; }
};

struct Rig {
    std::shared_ptr<Shared> s = std::make_shared<Shared>();
    Engine* engine = nullptr;
    std::unique_ptr<W> w;
    explicit Rig(std::size_t pending = 8) {
        auto e = std::make_unique<Engine>(s);
        engine = e.get();
        w = std::make_unique<W>(std::move(e), pending, 1024);
    }
    ~Rig() { release(); w->stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending); }
    void wait_decoding(int n) {
        std::unique_lock<std::mutex> l(s->m);
        s->cv.wait(l, [&] { return s->decoding >= n; });
    }
    void release() { std::lock_guard<std::mutex> l(s->m); s->allow_finish = true; s->cv.notify_all(); }
    W::Ticket submit(const std::string& p) {
        W::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::Explain;
        return w->submit(p, o);
    }
};

bool say(bool ok, const std::string& what) { if (!ok) std::cerr << "FAILED: " << what << "\n"; return ok; }
bool st(const W& w, const W::Ticket& t, RP phase, bool requested, FO outcome) {
    const auto x = w.status(t);
    const bool ok = x.phase == phase && x.cancel_requested == requested && x.outcome == outcome;
    if (!ok)
        std::cerr << "status " << request_phase_name(x.phase) << " requested=" << x.cancel_requested << " outcome="
                  << final_outcome_name(x.outcome) << "; wanted " << request_phase_name(phase) << " " << requested << " "
                  << final_outcome_name(outcome) << "\n";
    return ok;
}
std::string prefix(std::size_t n) { std::string b; for (std::size_t i = 0; i < n; ++i) b += "t" + std::to_string(i) + " "; return b; }

using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };
std::vector<Case> cases() { return {
    {"rc01_unknown_zero_future_and_wrong_instance", [] {
        Rig r;
        const auto a = r.submit("fast a");
        a.result.wait();
        W other(std::make_unique<Engine>(std::make_shared<Shared>()), 2, 1024);
        const bool ok = say(r.w->instance() != 0 && r.w->instance() != other.instance(), "distinct nonzero instances") &&
                        say(r.w->cancel(r.w->instance(), 0) == CR::UnknownRequest, "id 0") &&
                        say(r.w->cancel(r.w->instance(), a.id + 1) == CR::UnknownRequest, "never-issued id cannot be pre-cancelled") &&
                        say(r.w->cancel(other.instance(), a.id) == CR::WrongInstance, "another instance's ticket") &&
                        say(r.w->status(r.w->instance(), 99).phase == RP::Unknown, "unknown status");
        // The id that was "pre-cancelled" above is later issued and runs normally.
        const auto b = r.submit("fast b");
        other.stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
        return ok && say(b.id == a.id + 1 && b.result.get().code == W::ResultCode::Completed, "later request unaffected"); }},
    {"rc02_cancel_queued_before_start", [] {
        Rig r;
        const auto a = r.submit("hold a");
        r.wait_decoding(1);
        const auto b = r.submit("fast b");
        const bool queued = st(*r.w, b, RP::Queued, false, FO::None);
        const CR c = r.w->cancel(b);
        const auto rb = b.result.get();          // already terminal: no decode happened
        const bool ok = queued && say(c == CR::CancelledBeforeStart, "queued cancel") && say(rb.code == W::ResultCode::Cancelled, "b cancelled") &&
                        st(*r.w, b, RP::Finished, true, FO::Cancelled) && st(*r.w, a, RP::Running, false, FO::None);
        r.release();
        const auto ra = a.result.get();
        int turns; { std::lock_guard<std::mutex> l(r.s->m); turns = r.s->turns; }
        return ok && say(ra.code == W::ResultCode::Completed && ra.typed.outcome == TurnOutcome::Completed, "a completes") &&
               say(turns == 1, "engine never saw b") && say(r.w->cancel(b) == CR::AlreadyFinished, "second cancel of b"); }},
    {"rc03_cancel_active_mid_decode_keeps_exact_prefix", [] {
        Rig r;
        const auto a = r.submit("hold a");
        r.wait_decoding(1);
        const bool running = st(*r.w, a, RP::Running, false, FO::None);
        const CR c = r.w->cancel(a);
        const bool requested = st(*r.w, a, RP::Running, true, FO::None) || st(*r.w, a, RP::Finished, true, FO::Cancelled);
        const auto ra = a.result.get();
        const std::size_t n = ra.typed.counters.accepted;
        return running && say(c == CR::CancelRequested, "active cancel") && requested &&
               say(ra.code == W::ResultCode::Cancelled && ra.has_typed && ra.typed.outcome == TurnOutcome::Cancelled &&
                   ra.typed.stop == StopReason::Cancelled, "Cancelled, not Completed") &&
               say(n >= 1 && ra.typed.body == prefix(n) && ra.typed.counters.body_bytes == ra.typed.body.size(), "partial output retained exactly") &&
               st(*r.w, a, RP::Finished, true, FO::Cancelled); }},
    {"rc04_duplicate_and_concurrent_cancel", [] {
        Rig r;
        const auto a = r.submit("hold a");
        r.wait_decoding(1);
        // Hold the engine: it observes the flag only at its next 1 ms poll, so all 16 calls land
        // while the request is still running.
        std::vector<CR> got(16);
        std::vector<std::thread> threads;
        std::atomic<bool> go{false};
        for (std::size_t i = 0; i < got.size(); ++i)
            threads.emplace_back([&, i] { while (!go.load()) std::this_thread::yield(); got[i] = r.w->cancel(a); });
        go.store(true);
        for (auto& t : threads) t.join();
        int first = 0, again = 0, finished = 0;
        for (CR c : got) { first += c == CR::CancelRequested; again += c == CR::AlreadyRequested; finished += c == CR::AlreadyFinished; }
        const auto ra = a.result.get();
        return say(first == 1 && first + again + finished == 16, "exactly one CancelRequested (" + std::to_string(first) + "/" +
                                                                 std::to_string(again) + "/" + std::to_string(finished) + ")") &&
               say(ra.typed.outcome == TurnOutcome::Cancelled, "cancelled once") && say(r.w->cancel(a) == CR::AlreadyFinished, "after final"); }},
    {"rc05_cancel_after_completion_changes_nothing", [] {
        Rig r;
        const auto a = r.submit("fast a");
        const auto ra = a.result.get();
        return say(r.w->cancel(a) == CR::AlreadyFinished, "already finished") && say(ra.code == W::ResultCode::Completed && ra.text == "done", "result kept") &&
               st(*r.w, a, RP::Finished, false, FO::Completed); }},
    {"rc06_cancel_vs_final_race_reports_completed", [] {
        // The flag is installed while the engine is producing its last token; the authoritative
        // result is Completed, and status shows a cancel was requested but did not take effect.
        Rig r;
        const auto a = r.submit("race a");
        r.wait_decoding(1);
        const CR c = r.w->cancel(a);
        r.release();
        const auto ra = a.result.get();
        return say(c == CR::CancelRequested, "flag installed") &&
               say(ra.code == W::ResultCode::Completed && ra.typed.outcome == TurnOutcome::Completed, "no fabricated Cancelled") &&
               st(*r.w, a, RP::Finished, true, FO::Completed); }},
    {"rc07_no_cross_request_cancellation", [] {
        // Regression for the old check-then-set race (active id checked, then ONE shared flag
        // set): a late cancel of a finished request must never reach the next one.
        Rig r(4);
        bool ok = true;
        for (int i = 0; i < 300 && ok; ++i) {
            const auto a = r.submit("fast a");
            const auto b = r.submit("press 40");
            std::atomic<bool> stop{false};
            std::thread hammer([&] { while (!stop.load()) (void)r.w->cancel(a); });
            const auto rb = b.result.get();
            stop.store(true);
            hammer.join();
            const auto ra = a.result.get();
            ok = say(rb.typed.outcome == TurnOutcome::Completed && rb.typed.counters.accepted == 40,
                     "iteration " + std::to_string(i) + ": b was affected by a's cancel") &&
                 say(ra.code == W::ResultCode::Completed || ra.code == W::ResultCode::Cancelled, "a terminal");
        }
        return ok; }},
    {"rc08_stale_ticket_from_previous_worker", [] {
        auto shared = std::make_shared<Shared>();
        W::Ticket old;
        std::uint64_t old_instance = 0;
        {
            W first(std::make_unique<Engine>(shared), 2, 1024);
            old = first.submit("fast x");
            old.result.wait();
            old_instance = first.instance();
            first.stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
        }
        Rig r;
        const auto fresh = r.submit("hold y");      // same numeric id as `old`
        r.wait_decoding(1);
        const CR c = r.w->cancel(old);
        const bool unaffected = st(*r.w, fresh, RP::Running, false, FO::None);
        r.release();
        const auto rf = fresh.result.get();
        return say(old.id == fresh.id && old_instance != r.w->instance(), "same id, different instance") &&
               say(c == CR::WrongInstance, "stale identity refused") && unaffected &&
               say(rf.typed.outcome == TurnOutcome::Completed, "new request completes"); }},
    {"rc09_cancel_from_worker_callback", [] {
        // Concurrent callback: the pressure hook runs on the worker thread mid-decode and cancels
        // its own request. No deadlock. The 11th checkpoint has already passed the cancel check
        // when the hook sets the flag, so the 11th token completes and the 12th checkpoint stops.
        Rig r;
        W::Ticket t;
        std::atomic<int> calls{0};
        CR seen = CR::UnknownRequest;
        std::mutex tm;
        std::function<bool()> pressure = [&] {
            if (++calls == 11) { std::lock_guard<std::mutex> l(tm); seen = r.w->cancel(t); }
            return false;
        };
        W::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::Explain; o.pressure = &pressure;
        { std::lock_guard<std::mutex> l(tm); t = r.w->submit("press 100", o); }
        const auto rt = t.result.get();
        return say(seen == CR::CancelRequested, "callback cancel accepted") &&
               say(rt.typed.outcome == TurnOutcome::Cancelled && rt.typed.counters.accepted == 11 && rt.typed.body == prefix(11), "stops at the next checkpoint"); }},
    {"rc10_resource_pressure_is_partial_not_cancelled", [] {
        Rig r;
        std::atomic<int> calls{0};
        std::function<bool()> pressure = [&] { return ++calls > 25; };
        W::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::Explain; o.pressure = &pressure;
        const auto t = r.w->submit("press 100", o);
        const auto rt = t.result.get();
        return say(rt.code == W::ResultCode::Completed && rt.typed.outcome == TurnOutcome::Partial && rt.typed.stop == StopReason::ResourcePressure &&
                   rt.typed.counters.accepted == 25, "Partial(resource-pressure), exact 25 tokens") &&
               st(*r.w, t, RP::Finished, false, FO::Partial) && say(r.w->cancel(t) == CR::AlreadyFinished, "nothing to cancel"); }},
    {"rc11_same_resident_model_serves_after_cancel", [] {
        Rig r;
        const ModelResidency before = r.w->model_residency();
        const auto a = r.submit("hold a");
        r.wait_decoding(1);
        (void)r.w->cancel(a);
        const auto ra = a.result.get();
        const ModelResidency mid = r.w->model_residency();
        const auto b = r.submit("fast b");
        const auto rb = b.result.get();
        const ModelResidency after = r.w->model_residency();
        return say(ra.typed.outcome == TurnOutcome::Cancelled, "cancelled") &&
               say(before.reported && before.loaded && before.model == r.engine && before.load_serial == 1 && before.unload_count == 0, "resident before") &&
               say(mid.model == before.model && mid.load_serial == 1 && mid.unload_count == 0 && mid.loaded, "not unloaded or reloaded by cancel") &&
               say(rb.code == W::ResultCode::Completed && rb.text == "done", "next request served") &&
               say(after.model == before.model && after.load_serial == 1 && after.unload_count == 0, "same instance afterwards") &&
               say(!r.w->is_closed(), "worker still open"); }},
    {"rc12_terminal_history_is_bounded", [] {
        Rig r(4);
        std::vector<W::Ticket> all;
        for (std::size_t i = 0; i < W::kRetainedFinals + 6; ++i) { all.push_back(r.submit("fast")); all.back().result.wait(); }
        const auto oldest = r.w->status(all.front());
        const auto newest = r.w->status(all.back());
        return say(oldest.phase == RP::Finished && !oldest.outcome_retained && oldest.outcome == FO::None, "oldest evicted, still known finished") &&
               say(newest.outcome_retained && newest.outcome == FO::Completed, "recent retained") &&
               say(r.w->cancel(all.front()) == CR::AlreadyFinished, "evicted id is finished, not unknown"); }},
    {"rc13_record_jobs", [] {
        Rig r;
        const auto a = r.submit("hold a");
        r.wait_decoding(1);
        const auto rec = r.w->submit_record("q", "answer", false);
        const CR queued = r.w->cancel(rec);
        r.release();
        a.result.wait();
        const auto rec2 = r.w->submit_record("q", "answer", false);
        const auto rr2 = rec2.result.get();
        return say(queued == CR::CancelledBeforeStart && rec.result.get().code == W::ResultCode::Cancelled, "queued record removable") &&
               say(rr2.code == W::ResultCode::Completed && r.w->cancel(rec2) == CR::AlreadyFinished, "finished record"); }},
    {"rc14_legacy_engine_running_is_not_cancellable", [] {
        struct Legacy final : IEngine {
            std::shared_ptr<Shared> s;
            explicit Legacy(std::shared_ptr<Shared> sh) : s(std::move(sh)) {}
            bool load_model_asset(const std::string&) override { return true; }
            void unload_model_asset() override {}
            std::string predict_next_sequence(const std::string&) override {
                std::unique_lock<std::mutex> l(s->m);
                ++s->decoding; s->cv.notify_all();
                s->cv.wait(l, [&] { return s->allow_finish; });
                return "legacy";
            }
            std::size_t get_memory_footprint() const override { return 0; }
            void clear_compute_state() override {}
        };
        auto sh = std::make_shared<Shared>();
        W w(std::make_unique<Legacy>(sh), 2, 1024);
        const auto t = w.submit("anything");
        { std::unique_lock<std::mutex> l(sh->m); sh->cv.wait(l, [&] { return sh->decoding >= 1; }); }
        const CR c = w.cancel(t);
        { std::lock_guard<std::mutex> l(sh->m); sh->allow_finish = true; sh->cv.notify_all(); }
        const auto rt = t.result.get();
        w.stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
        return say(c == CR::NotCancellable, "honest: legacy call cannot observe a flag") &&
               say(rt.code == W::ResultCode::Completed && rt.text == "legacy", "completes") && say(!w.model_residency().reported, "no residency claim"); }},
    {"rc15_legacy_wrappers_stay_scoped", [] {
        Rig r;
        const auto a = r.submit("hold a");
        r.wait_decoding(1);
        const auto b = r.submit("fast b");
        const bool active_on_queued = r.w->cancel_active(b.id);       // must not dequeue b
        const bool pending_on_active = r.w->cancel_pending(a.id);      // must not flag a
        const bool still = st(*r.w, b, RP::Queued, false, FO::None) && st(*r.w, a, RP::Running, false, FO::None);
        const bool active = r.w->cancel_active(a.id);
        const auto ra = a.result.get();
        const auto rb = b.result.get();
        return say(!active_on_queued && !pending_on_active && still, "wrappers keep their old scope") &&
               say(active && ra.typed.outcome == TurnOutcome::Cancelled && rb.code == W::ResultCode::Completed, "a cancelled, b served"); }},
    {"rc16_shutdown_settles_every_request", [] {
        auto rig = std::make_unique<Rig>();
        const auto a = rig->submit("hold a");
        rig->wait_decoding(1);
        const auto b = rig->submit("fast b");
        (void)rig->w->cancel(a);
        rig->w->stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
        const auto ra = a.result.get();
        const auto rb = b.result.get();
        const bool ok = say(ra.typed.outcome == TurnOutcome::Cancelled, "active settled as Cancelled") &&
                        say(rb.code == W::ResultCode::Cancelled, "pending settled as Cancelled") &&
                        st(*rig->w, b, RP::Finished, false, FO::Cancelled);
        rig.reset();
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

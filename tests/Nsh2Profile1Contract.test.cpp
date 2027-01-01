// NSH2 Cancel Profile 1 portable contract (Phase B, simulated). DOT NANSHE-NSH2-R02-DOT-PLAYBOOK-B01
// runbooks NSH2-QA-001, NSH2-ARCH-002, NSH2-SEC-002. The real InferenceWorker runs with a scripted
// typed engine; protocol state is exercised through the Profile 1 unit and an inert fake event
// adapter defined in this file only. No I/O, no pipe, no network, no timing sleeps: every wait is
// bounded by a watchdog and every ordering is forced by a barrier or by the fake clock.
#include <core/InferenceWorker.h>
#include <core/ITypedEngine.h>
#include <core/InferenceFailure.h>
#include <core/GenerationOutcome.h>
#include <datapacket/Sha256.h>
#include <transport/FrameProtocolV2.h>
#include <transport/Nsh2Profile1.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <future>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nanshe::core {
class InferenceWorkerTestAccess {   // the only definition, in this test alone
public:
    static std::unique_ptr<InferenceWorker> make(std::unique_ptr<IEngine> e, const WorkerTestObservers& o) {
        return std::unique_ptr<InferenceWorker>(new InferenceWorker(std::move(e), 4, 1024, o));
    }
};
} // namespace nanshe::core

using namespace nanshe::core;
namespace p1 = nanshe::transport::nsh2p1;
using W = InferenceWorker;
using CR = W::CancelResult;
using RP = W::RequestPhase;
using Origin = W::SettlementOrigin;

namespace {
constexpr auto kBound = std::chrono::seconds(5);

// ---- bounded one-shot barrier ----------------------------------------------------------------
class Gate {
public:
    void arm() { std::lock_guard<std::mutex> l(m_); armed_ = true; reached_ = false; released_ = false; }
    void hold() noexcept {
        try {
            std::unique_lock<std::mutex> l(m_);
            if (!armed_ || open_) return;
            armed_ = false; reached_ = true; cv_.notify_all();
            if (!cv_.wait_for(l, kBound, [&] { return released_ || open_; })) watchdog_ = true;
        } catch (...) { fault_ = true; }
    }
    bool wait_reached() { std::unique_lock<std::mutex> l(m_); return cv_.wait_for(l, kBound, [&] { return reached_; }); }
    void release() { std::lock_guard<std::mutex> l(m_); released_ = true; cv_.notify_all(); }
    void open() { std::lock_guard<std::mutex> l(m_); open_ = true; armed_ = false; cv_.notify_all(); }
    bool clean() { std::lock_guard<std::mutex> l(m_); return !watchdog_ && !fault_; }
private:
    std::mutex m_; std::condition_variable cv_;
    bool armed_ = false, reached_ = false, released_ = false, open_ = false, watchdog_ = false, fault_ = false;
};

// ---- scripted engines --------------------------------------------------------------------------
struct EngineBase : IEngine {
    bool load_model_asset(const std::string&) override { return true; }
    void unload_model_asset() override {}
    std::size_t get_memory_footprint() const override { return 0; }
    void clear_compute_state() override {}
};

// Typed engine: returns the scripted result for the prompt, or throws for "throw:*" prompts.
// "obey:*" prompts return Cancelled (with the given prefix) when the request's flag is set.
struct Typed final : EngineBase, ITypedEngine {
    Gate* entry = nullptr;
    std::map<std::string, GenerationResult> script;
    std::mutex m; int calls = 0;
    std::string predict_next_sequence(const std::string&) override { return "legacy"; }
    GenerationResult generate_turn(std::string_view prompt, const TypedTurnOptions& o) override {
        { std::lock_guard<std::mutex> l(m); ++calls; }
        if (entry) entry->hold();
        const std::string p(prompt);
        if (p == "throw:failure") throw InferenceFailure(InferenceFailureCode::BackendError);
        if (p == "throw:runtime") throw std::runtime_error("backend detail that must not cross the worker");
        if (p.rfind("obey:", 0) == 0 && o.cancel && o.cancel->load()) {
            GenerationResult g; g.outcome = TurnOutcome::Cancelled; g.stop = StopReason::Cancelled;
            g.body = p.substr(5); g.check = g.body.empty() ? StructureCheck::NotRun : StructureCheck::NotApplicable;
            g.counters.sampled = g.counters.accepted = g.counters.emitted = static_cast<std::uint32_t>(g.body.size());
            g.counters.body_bytes = static_cast<std::uint32_t>(g.body.size()); g.backend = BackendKind::Mock;
            return g;
        }
        const auto it = script.find(p);
        if (it != script.end()) return it->second;
        GenerationResult g; g.outcome = TurnOutcome::Completed; g.stop = StopReason::ModelEog;
        g.check = StructureCheck::NotApplicable; g.body = "done"; g.backend = BackendKind::Mock;
        g.counters.sampled = g.counters.accepted = g.counters.emitted = 1; g.counters.body_bytes = 4;
        return g;
    }
    bool record_turn(std::string_view, std::string_view, bool) override { return true; }
    int engine_calls() { std::lock_guard<std::mutex> l(m); return calls; }
};
struct Legacy final : EngineBase {
    Gate* entry = nullptr;
    bool throws = false;
    std::string predict_next_sequence(const std::string&) override {
        if (entry) entry->hold();
        if (throws) throw InferenceFailure(InferenceFailureCode::BackendError);
        return "legacy text";
    }
};

// ---- worker rig with the Phase A pre-start observer and a retirement record ---------------------
struct Rig {
    Gate acquire;
    Gate entry;   // engine-entry barrier (barrier 2), owned here so teardown can always open it
    std::mutex m; std::condition_variable cv; std::vector<std::uint64_t> retired;
    Typed* typed = nullptr;
    std::unique_ptr<W> w;
    static void on_acquire(void* c, std::uint64_t) noexcept { static_cast<Rig*>(c)->acquire.hold(); }
    static void on_retire(void* c, std::uint64_t id) noexcept {
        auto* r = static_cast<Rig*>(c);
        try { std::lock_guard<std::mutex> l(r->m); r->retired.push_back(id); r->cv.notify_all(); } catch (...) {}
    }
    explicit Rig(std::unique_ptr<IEngine> engine = nullptr) {
        if (!engine) { auto t = std::make_unique<Typed>(); typed = t.get(); engine = std::move(t); }
        else typed = dynamic_cast<Typed*>(engine.get());
        if (typed) typed->entry = &entry;
        WorkerTestObservers o; o.context = this; o.after_acquire = &Rig::on_acquire; o.after_retire = &Rig::on_retire;
        w = InferenceWorkerTestAccess::make(std::move(engine), o);
    }
    ~Rig() { stop(); }
    void stop() {
        if (!w) return;
        acquire.open();
        entry.open();
        w->stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
        w.reset();
    }
    bool wait_retired(std::uint64_t id) {
        std::unique_lock<std::mutex> l(m);
        return cv.wait_for(l, kBound, [&] { for (auto x : retired) if (x == id) return true; return false; });
    }
    W::Ticket submit(const std::string& p) {
        W::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::QuickChat;
        return w->submit(p, o);
    }
};

bool say(bool ok, const std::string& what) { if (!ok) std::cerr << "FAILED: " << what << "\n"; return ok; }
bool ready(const W::Ticket& t) { return t.result.wait_for(kBound) == std::future_status::ready; }

// ---- Final payload reader (test-side, fixed offsets) ------------------------------------------
std::uint32_t u32(const std::array<std::uint8_t, 80>& p, std::size_t at) {
    return static_cast<std::uint32_t>(p[at]) | (static_cast<std::uint32_t>(p[at + 1]) << 8) |
           (static_cast<std::uint32_t>(p[at + 2]) << 16) | (static_cast<std::uint32_t>(p[at + 3]) << 24);
}
std::uint64_t u64(const std::array<std::uint8_t, 80>& p, std::size_t at) {
    std::uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[at + static_cast<std::size_t>(i)];
    return v;
}
struct Expect {
    int outcome, stop, check, backend;
    std::uint32_t prompt, sampled, accepted, emitted, context, body_bytes, slices, diagnostic, flags;
    std::string body;
};
bool final_is(const p1::FinalDecision& d, const Expect& e, std::uint64_t ticket, const std::string& label) {
    if (!say(d.disposition == p1::FinalDisposition::Emit, label + ": Final emitted")) return false;
    const auto& p = d.payload;
    const auto digest = salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(e.body.data()), e.body.size());
    const bool ok = p[0] == e.outcome && p[1] == e.stop && p[2] == e.check && p[3] == e.backend &&
                    u32(p, 4) == e.prompt && u32(p, 8) == e.sampled && u32(p, 12) == e.accepted && u32(p, 16) == e.emitted &&
                    u32(p, 20) == e.context && u32(p, 24) == e.body_bytes && u32(p, 28) == e.slices &&
                    u32(p, 32) == e.diagnostic && u32(p, 36) == e.flags && u64(p, 40) == ticket &&
                    std::memcmp(&p[48], digest.data(), 32) == 0;
    if (!ok)
        std::cerr << label << ": got outcome " << int(p[0]) << " stop " << int(p[1]) << " check " << int(p[2]) << " backend "
                  << int(p[3]) << " counters " << u32(p, 4) << "/" << u32(p, 8) << "/" << u32(p, 12) << "/" << u32(p, 16) << "/"
                  << u32(p, 20) << "/" << u32(p, 24) << "/" << u32(p, 28) << " diag " << u32(p, 32) << " flags " << u32(p, 36)
                  << " turn " << u64(p, 40) << "\n";
    return say(ok, label + ": exact Final bytes");
}
bool closed(const p1::FinalDecision& d, const std::string& label) {
    bool zero = true;
    for (auto b : d.payload) if (b) zero = false;
    return say(d.disposition == p1::FinalDisposition::CloseWithoutFinal && zero, label + ": closes without a Final");
}

GenerationResult typed_result(TurnOutcome o, StopReason s, StructureCheck c, const std::string& body,
                              std::uint32_t sampled, std::uint32_t accepted, std::uint32_t emitted) {
    GenerationResult g; g.outcome = o; g.stop = s; g.check = c; g.body = body; g.backend = BackendKind::Mock;
    g.counters.prompt_tokens = 9; g.counters.sampled = sampled; g.counters.accepted = accepted; g.counters.emitted = emitted;
    g.counters.context_tokens = 2048; g.counters.slices = 1; g.counters.body_bytes = static_cast<std::uint32_t>(body.size());
    return g;
}

// Runs one scripted typed result through the real worker and returns (its ticket, settled Result).
std::pair<W::Ticket, W::Result> through_worker(const GenerationResult& g) {
    Rig r;
    r.typed->script["row"] = g;
    const auto t = r.submit("row");
    if (!ready(t)) return {W::Ticket{}, W::Result{}};
    return {t, t.result.get()};
}

int sel_status(CR c) {
    switch (c) {
    case CR::CancelRequested: return 1;
    case CR::AlreadyRequested: return 2;
    case CR::CancelledBeforeStart: return 3;
    case CR::AlreadyFinished: return 4;
    default: return 0;   // NotCancellable / UnknownRequest / WrongInstance: no CancelAck exists
    }
}
std::uint8_t sel_phase(RP p) {
    switch (p) {
    case RP::Queued: return 1;
    case RP::Running: return 2;
    case RP::Finished: return 3;
    default: return 0;
    }
}

// =============================================================================================
// NSH2-QA-001
// =============================================================================================

bool qa001_typed_table() {
    bool ok = true;
    struct Row { const char* label; GenerationResult g; bool commit; Expect e; };
    auto row = [](const char* label, TurnOutcome o, StopReason s, StructureCheck c, const std::string& body, std::uint32_t sm,
                  std::uint32_t ac, std::uint32_t em, DiagnosticCode d, bool commit, std::uint32_t flags) {
        Row r{label, typed_result(o, s, c, body, sm, ac, em), commit, {}};
        r.g.diagnostic = d; r.g.history_committed = commit;
        const std::uint32_t slices = o == TurnOutcome::Refused ? 0 : 1;   // a refusal ran no slice
        r.g.counters.slices = slices;
        r.e = Expect{static_cast<int>(o), static_cast<int>(s), static_cast<int>(c), 4, 9, sm, ac, em, 2048,
                     static_cast<std::uint32_t>(body.size()), slices, static_cast<std::uint32_t>(d), flags, body};
        return r;
    };
    using TO = TurnOutcome; using SR = StopReason; using SC = StructureCheck; using DC = DiagnosticCode;
    const std::vector<Row> legal = {
        row("Completed EOG/NotApplicable", TO::Completed, SR::ModelEog, SC::NotApplicable, "hello", 2, 1, 1, DC::None, false, 0),
        row("Completed ConfiguredStop/Passed, committed", TO::Completed, SR::ConfiguredStop, SC::Passed, "int main(){}", 6, 5, 5, DC::None, true, 2),
        row("Partial EOG/Incomplete, committed", TO::Partial, SR::ModelEog, SC::Incomplete, "int main(){", 5, 4, 4, DC::None, true, 2),
        row("Partial EOG/Invalid (REF-2)", TO::Partial, SR::ModelEog, SC::Invalid, "{]", 3, 2, 2, DC::None, false, 0),
        row("Partial TotalTokens", TO::Partial, SR::TotalTokens, SC::NotApplicable, "long answer", 8, 8, 8, DC::None, true, 2),
        row("Partial DecodeError", TO::Partial, SR::DecodeError, SC::NotApplicable, "pre", 3, 3, 3, DC::None, false, 0),
        row("Failed InvalidOutput, discarded body, real counters", TO::Failed, SR::InvalidOutput, SC::NotRun, "", 3, 3, 2, DC::UnsafeLiteral, false, 0),
        row("Failed EOG empty", TO::Failed, SR::ModelEog, SC::NotRun, "", 1, 0, 0, DC::EmptyOutput, false, 0),
        row("Refused typed after admission", TO::Refused, SR::AdmissionRefused, SC::NotRun, "", 0, 0, 0, DC::ModelDoesNotFit, false, 0),
    };
    for (const auto& r : legal) {
        const auto [t, res] = through_worker(r.g);
        ok = say(t.id != 0 && res.origin == Origin::TypedEngine && res.cancel_recorded == false, std::string(r.label) + ": worker facts") && ok;
        ok = final_is(p1::encode_final(res, t, true), r.e, t.id, r.label) && ok;
    }
    // A typed refusal keeps a true recorded cancel (DOT): cancel at engine entry, engine refuses.
    {
        Rig rig; Gate& entry = rig.entry;
        auto g = typed_result(TurnOutcome::Refused, StopReason::AdmissionRefused, StructureCheck::NotRun, "", 0, 0, 0);
        g.diagnostic = DiagnosticCode::ResourceUnknown; g.counters.slices = 0; rig.typed->script["refuse"] = g;
        entry.arm();
        const auto t = rig.submit("refuse");
        ok = say(entry.wait_reached(), "refusal: engine entered") && ok;
        ok = say(rig.w->cancel(t) == CR::CancelRequested, "refusal: cancel recorded") && ok;
        entry.release();
        ok = say(ready(t), "refusal settles") && ok;
        const auto res = t.result.get();
        ok = final_is(p1::encode_final(res, t, true), Expect{3, 13, 2, 4, 9, 0, 0, 0, 2048, 0, 0, 5, 1, ""}, t.id,
                      "Refused with recorded cancel") && ok;
        ok = say(entry.clean(), "refusal barrier clean") && ok;
    }
    // Typed Cancelled from the engine: prefix kept, flag recorded, never committed.
    {
        Rig rig; Gate& entry = rig.entry;
        entry.arm();
        const auto t = rig.submit("obey:par");
        ok = say(entry.wait_reached(), "typed cancel: engine entered") && ok;
        ok = say(rig.w->cancel(t) == CR::CancelRequested, "typed cancel: flag installed") && ok;
        entry.release();
        ok = say(ready(t), "typed cancel settles") && ok;
        const auto res = t.result.get();
        ok = final_is(p1::encode_final(res, t, true), Expect{5, 8, 1, 4, 0, 3, 3, 3, 0, 3, 0, 0, 1, "par"}, t.id,
                      "typed Cancelled with prefix") && ok;
    }
    // Illegal tuples and domains close without a Final.
    struct Bad { const char* label; GenerationResult g; bool scripted; };
    auto bad = [](const char* label, GenerationResult g, bool scripted = true) { return Bad{label, std::move(g), scripted}; };
    auto completed = typed_result(TurnOutcome::Completed, StopReason::ModelEog, StructureCheck::NotApplicable, "ok", 1, 1, 1);
    auto c_invalid = completed; c_invalid.check = StructureCheck::Invalid;
    auto p_legacy = typed_result(TurnOutcome::Partial, StopReason::UnknownLegacy, StructureCheck::NotApplicable, "x", 1, 1, 1);
    auto f_body = typed_result(TurnOutcome::Failed, StopReason::Deadline, StructureCheck::NotRun, "leak", 1, 1, 1);
    auto r_decode = typed_result(TurnOutcome::Refused, StopReason::AdmissionRefused, StructureCheck::NotRun, "", 1, 0, 0);
    r_decode.diagnostic = DiagnosticCode::ModelDoesNotFit; r_decode.counters.slices = 0;
    auto r_nodiag = typed_result(TurnOutcome::Refused, StopReason::AdmissionRefused, StructureCheck::NotRun, "", 0, 0, 0);
    r_nodiag.counters.slices = 0;
    auto c_utf8 = completed; c_utf8.body = std::string("\xC3\x28", 2); c_utf8.counters.body_bytes = 2;
    auto c_big = completed; c_big.body.assign(16385, 'a'); c_big.counters.body_bytes = 16385;
    auto c_cap = completed; c_cap.body.assign(16384, 'a'); c_cap.counters.body_bytes = 16384;
    auto c_diag = completed; c_diag.diagnostic = DiagnosticCode::ResourceUnknown;
    auto c_unrecorded = typed_result(TurnOutcome::Cancelled, StopReason::Cancelled, StructureCheck::NotRun, "", 0, 0, 0);
    auto c_committed = typed_result(TurnOutcome::Cancelled, StopReason::Cancelled, StructureCheck::NotRun, "", 0, 0, 0);
    const std::vector<Bad> illegal = {
        bad("Completed with check Invalid", c_invalid), bad("Partial with UnknownLegacy stop", p_legacy),
        bad("Failed carrying a body", f_body), bad("Refused with decode activity", r_decode),
        bad("Refused without a diagnostic", r_nodiag), bad("body not UTF-8", c_utf8), bad("body over 16,384", c_big),
        bad("Completed with a diagnostic", c_diag), bad("Mock backend outside scripted tests", completed, false),
        bad("Cancelled without a recorded cancel", c_unrecorded),
    };
    for (const auto& b : illegal) {
        const auto [t, res] = through_worker(b.g);
        ok = closed(p1::encode_final(res, t, b.scripted), b.label) && ok;
    }
    {
        const auto [t, res] = through_worker(c_cap);
        ok = say(p1::encode_final(res, t, true).disposition == p1::FinalDisposition::Emit, "body exactly 16,384 is emitted") && ok;
        W::Ticket zero = t; zero.id = 0;
        ok = closed(p1::encode_final(res, zero, true), "ticket 0 is not a worker Final") && ok;
    }
    (void) c_committed;
    return ok;
}

bool qa001_normalised_shapes() {
    bool ok = true;
    // Pre-start cancel (Phase A window).
    {
        Rig r; r.acquire.arm();
        const auto a = r.submit("obey:");
        ok = say(r.acquire.wait_reached(), "A at barrier 1") && ok;
        ok = say(r.w->cancel(a) == CR::CancelRequested, "pre-start cancel") && ok;
        r.acquire.release();
        ok = say(ready(a), "A settles") && ok;
        const auto res = a.result.get();
        ok = say(res.origin == Origin::CancelledBeforeEngine && res.cancel_recorded == true && r.typed->engine_calls() == 0,
                 "pre-start origin, recorded flag, zero engine calls") && ok;
        ok = final_is(p1::encode_final(res, a, false), Expect{5, 8, 2, 3, 0, 0, 0, 0, 0, 0, 0, 0, 1, ""}, a.id,
                      "normalised pre-start Cancelled") && ok;
    }
    // Queue removal before pickup: same honest tuple, its own ticket.
    {
        Rig r; r.acquire.arm();
        const auto a = r.submit("hold");
        ok = say(r.acquire.wait_reached(), "A at barrier 1") && ok;
        const auto b = r.submit("queued");
        ok = say(r.w->cancel(b) == CR::CancelledBeforeStart, "B removed from the queue") && ok;
        const auto res = b.result.get();
        ok = say(res.origin == Origin::CancelledBeforeEngine && res.cancel_recorded == true, "queue-removal facts") && ok;
        ok = final_is(p1::encode_final(res, b, false), Expect{5, 8, 2, 3, 0, 0, 0, 0, 0, 0, 0, 0, 1, ""}, b.id,
                      "normalised queue-removal Cancelled") && ok;
        r.acquire.release();
        ok = say(ready(a), "A completes") && ok;
    }
    // Typed-engine exceptions: counters unavailable, history unknown; text never crosses.
    for (const char* p : {"throw:failure", "throw:runtime"}) {
        Rig r;
        const auto t = r.submit(p);
        ok = say(ready(t), std::string(p) + " settles") && ok;
        const auto res = t.result.get();
        ok = say(res.origin == Origin::EngineException && res.cancel_recorded == false && res.text.empty(),
                 std::string(p) + ": exception facts") && ok;
        ok = final_is(p1::encode_final(res, t, false), Expect{4, 10, 2, 3, 0, 0, 0, 0, 0, 0, 0, 0, 12, ""}, t.id,
                      std::string(p) + ": normalised exception Failed") && ok;
    }
    // Exception after a recorded cancel keeps bit 0.
    {
        Rig r; Gate& entry = r.entry; entry.arm();
        const auto t = r.submit("throw:failure");
        ok = say(entry.wait_reached(), "engine entered") && ok;
        ok = say(r.w->cancel(t) == CR::CancelRequested, "cancel recorded") && ok;
        entry.release();
        ok = say(ready(t), "settles") && ok;
        ok = final_is(p1::encode_final(t.result.get(), t, false), Expect{4, 10, 2, 3, 0, 0, 0, 0, 0, 0, 0, 0, 13, ""}, t.id,
                      "exception with recorded cancel") && ok;
    }
    // Inert shape mismatches never borrow a normalised tuple.
    {
        // Fixture identity (no worker settled these Results): bound to their own fixture ticket so
        // that only the shape decides.
        W::Ticket fx; fx.instance = 41; fx.id = 7;
        W::Result r; r.code = W::ResultCode::Cancelled; r.origin = Origin::CancelledBeforeEngine; r.cancel_recorded = false;
        r.settled_instance = fx.instance; r.settled_ticket = fx.id;
        ok = closed(p1::encode_final(r, fx, false), "pre-engine Cancelled without a recorded cancel") && ok;
        W::Result x; x.code = W::ResultCode::Failed; x.origin = Origin::EngineException; x.cancel_recorded = false; x.has_typed = true;
        x.settled_instance = fx.instance; x.settled_ticket = fx.id;
        ok = closed(p1::encode_final(x, fx, false), "exception origin with a typed payload") && ok;
        W::Result y; y.code = W::ResultCode::Completed; y.origin = Origin::EngineException; y.cancel_recorded = false;
        y.settled_instance = fx.instance; y.settled_ticket = fx.id;
        ok = closed(p1::encode_final(y, fx, false), "exception origin with a non-Failed code") && ok;
    }
    return ok;
}

bool qa001_fail_closed_origin() {
    bool ok = true;
    // Legacy engine: success and exception both close; the typed exception emits (witness W2).
    {
        auto e = std::make_unique<Legacy>();
        W w(std::move(e), 4, 1024);
        W::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::QuickChat;
        const auto t = w.submit("x", o);
        ok = say(ready(t), "legacy settles") && ok;
        const auto res = t.result.get();
        ok = say(res.origin == Origin::UnsupportedLegacy && res.cancel_recorded == false, "legacy origin") && ok;
        ok = closed(p1::encode_final(res, t, false), "legacy engine success") && ok;
        w.stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
    }
    {
        auto e = std::make_unique<Legacy>(); e->throws = true;
        W w(std::move(e), 4, 1024);
        W::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::QuickChat;
        const auto t = w.submit("x", o);
        ok = say(ready(t), "legacy exception settles") && ok;
        const auto res = t.result.get();
        ok = say(res.origin == Origin::UnsupportedLegacy, "legacy exception is not EngineException") && ok;
        ok = closed(p1::encode_final(res, t, false), "legacy engine exception") && ok;
        w.stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
    }
    // Worker shutdown settles a queued request: WorkerShutdown, no Final. Forced order: A held at
    // barrier 1, B queued, stop requested (pending discarded), then A released.
    {
        Rig r; r.acquire.arm();
        const auto a = r.submit("hold");
        ok = say(r.acquire.wait_reached(), "A at barrier 1") && ok;
        const auto b = r.submit("queued");
        ok = say(r.w->request_stop(InferenceDispatchQueue::StopMode::DiscardPending) == 1, "B discarded by stop") && ok;
        r.acquire.release();
        r.stop();
        ok = say(b.result.wait_for(std::chrono::seconds(0)) == std::future_status::ready, "B settled at shutdown") && ok;
        const auto res = b.result.get();
        ok = say(res.origin == Origin::WorkerShutdown && res.cancel_recorded == false && res.code == W::ResultCode::Cancelled,
                 "shutdown facts: not a requested cancel") && ok;
        ok = closed(p1::encode_final(res, b, false), "worker shutdown settlement") && ok;
        const auto ra = a.result.get();
        ok = say(ra.origin == Origin::TypedEngine, "A itself completed normally") && ok;
    }
    // Record job (typed engine): not a Profile 1 turn.
    {
        Rig r;
        const auto t = r.w->submit_record("u", "a", false);
        ok = say(ready(t), "record settles") && ok;
        const auto res = t.result.get();
        ok = say(res.origin == Origin::UnsupportedLegacy, "record origin") && ok;
        ok = closed(p1::encode_final(res, t, false), "record job") && ok;
    }
    // Default/unknown and missing flag.
    {
        W::Ticket fx; fx.instance = 41; fx.id = 3;   // fixture identity: only origin Unknown decides
        W::Result r; r.settled_instance = fx.instance; r.settled_ticket = fx.id;
        ok = closed(p1::encode_final(r, fx, true), "origin Unknown") && ok;
        const auto [gt, good] = through_worker(typed_result(TurnOutcome::Completed, StopReason::ModelEog, StructureCheck::NotApplicable, "ok", 1, 1, 1));
        auto noflag = good; noflag.cancel_recorded.reset();
        ok = closed(p1::encode_final(noflag, gt, true), "missing recorded flag") && ok;
        auto mismatch = good; mismatch.code = W::ResultCode::Failed;
        ok = closed(p1::encode_final(mismatch, gt, true), "legacy code disagrees with typed outcome") && ok;
    }
    // NotCancellable on a running legacy job: an adapter fault for a stored cancellable ticket
    // (no CancelAck status exists for it), and its result has no Profile 1 Final either.
    {
        Gate entry; auto e = std::make_unique<Legacy>(); e->entry = &entry;
        W w(std::move(e), 4, 1024);
        W::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::QuickChat;
        entry.arm();
        const auto t = w.submit("x", o);
        ok = say(entry.wait_reached(), "legacy job running") && ok;
        const auto obs = w.cancel_observe(t.instance, t.id);
        ok = say(obs.result == CR::NotCancellable && obs.phase == RP::Running, "NotCancellable observed while Running") && ok;
        ok = say(sel_status(obs.result) == 0, "NotCancellable maps to no CancelAck status (fault)") && ok;
        entry.release();
        ok = say(ready(t), "legacy settles") && ok;
        ok = closed(p1::encode_final(t.result.get(), t, false), "non-cancellable legacy job") && ok;
        w.stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
    }
    return ok;
}

bool qa001_atomic_cancel_pairs() {
    bool ok = true;
    // Exhaustive pair table: exactly the six legal pairs.
    int legal = 0;
    for (std::uint16_t s = 0; s <= 8; ++s)
        for (std::uint8_t ph = 0; ph <= 4; ++ph)
            if (p1::cancel_ack_pair_valid(s, ph)) ++legal;
    ok = say(legal == 6 && p1::cancel_ack_pair_valid(1, 1) && p1::cancel_ack_pair_valid(1, 2) && p1::cancel_ack_pair_valid(2, 1) &&
             p1::cancel_ack_pair_valid(2, 2) && p1::cancel_ack_pair_valid(3, 3) && p1::cancel_ack_pair_valid(4, 3) &&
             !p1::cancel_ack_pair_valid(1, 3) && !p1::cancel_ack_pair_valid(3, 1) && !p1::cancel_ack_pair_valid(5, 3),
             "pair table: exactly six legal pairs") && ok;
    Rig r; Gate& entry = r.entry;
    // Queued removal: (3, Finished).
    r.acquire.arm();
    const auto a = r.submit("obey:");
    ok = say(r.acquire.wait_reached(), "A at barrier 1") && ok;
    const auto b = r.submit("queued");
    const auto ob = r.w->cancel_observe(b.instance, b.id);
    ok = say(ob.result == CR::CancelledBeforeStart && ob.phase == RP::Finished &&
             p1::cancel_ack_pair_valid(static_cast<std::uint16_t>(sel_status(ob.result)), sel_phase(ob.phase)), "queued removal (3,3)") && ok;
    // Pre-start window: (1, Queued) then (2, Queued) -- witness W3 now legal from one observation.
    const auto o1 = r.w->cancel_observe(a.instance, a.id);
    const auto o2 = r.w->cancel_observe(a.instance, a.id);
    ok = say(o1.result == CR::CancelRequested && o1.phase == RP::Queued && p1::cancel_ack_pair_valid(1, sel_phase(o1.phase)),
             "pre-start (1,1)") && ok;
    ok = say(o2.result == CR::AlreadyRequested && o2.phase == RP::Queued && p1::cancel_ack_pair_valid(2, sel_phase(o2.phase)),
             "repeat before start (2,1)") && ok;
    r.acquire.release();
    ok = say(ready(a), "A settles") && ok;
    // After settlement: (4, Finished).
    const auto o3 = r.w->cancel_observe(a.instance, a.id);
    ok = say(o3.result == CR::AlreadyFinished && o3.phase == RP::Finished && p1::cancel_ack_pair_valid(4, 3), "after settlement (4,3)") && ok;
    // Running: (1, Running) then (2, Running).
    entry.arm();
    const auto c = r.submit("obey:");
    ok = say(entry.wait_reached(), "C at engine entry") && ok;
    const auto o4 = r.w->cancel_observe(c.instance, c.id);
    const auto o5 = r.w->cancel_observe(c.instance, c.id);
    ok = say(o4.result == CR::CancelRequested && o4.phase == RP::Running && p1::cancel_ack_pair_valid(1, 2), "running (1,2)") && ok;
    ok = say(o5.result == CR::AlreadyRequested && o5.phase == RP::Running && p1::cancel_ack_pair_valid(2, 2), "repeat running (2,2)") && ok;
    entry.release();
    ok = say(ready(c), "C settles") && ok;
    // No-ACK results carry phase Unknown; legacy cancel() equals cancel_observe().result.
    const auto u = r.w->cancel_observe(r.w->instance(), 999);
    const auto wi = r.w->cancel_observe(r.w->instance() + 1, a.id);
    ok = say(u.result == CR::UnknownRequest && u.phase == RP::Unknown && wi.result == CR::WrongInstance && wi.phase == RP::Unknown,
             "unknown / wrong instance carry no phase") && ok;
    ok = say(r.w->cancel(a) == CR::AlreadyFinished && r.w->cancel(r.w->instance(), 999) == CR::UnknownRequest, "legacy cancel() unchanged") && ok;
    ok = say(entry.clean() && r.acquire.clean(), "barriers clean") && ok;
    return ok;
}

bool qa001_staged_compat() {
    namespace v2 = nanshe::transport::v2;
    bool ok = true;
    // The staged codec keeps its own rules: type 7 with an empty payload decodes, type 8 does not.
    auto header = [](std::uint16_t type, std::uint32_t len) {
        std::array<std::uint8_t, 24> h{};
        h[0] = 'N'; h[1] = 'S'; h[2] = 'H'; h[3] = '2'; h[4] = 2; h[6] = static_cast<std::uint8_t>(type);
        for (int i = 0; i < 4; ++i) h[8 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(len >> (8 * i));
        h[12] = 2;
        return h;
    };
    v2::Header out;
    const auto h7 = header(7, 0), h8 = header(8, 48);
    ok = say(v2::decode_header(h7.data(), h7.size(), out) == v2::Status::Ok && out.type == v2::Type::Cancel, "staged: type 7 decodes") && ok;
    ok = say(v2::decode_header(h8.data(), h8.size(), out) != v2::Status::Ok, "staged: type 8 rejected (expected staged behaviour)") && ok;
    // Field layout parity: with flags 0 the Profile 1 bytes equal the staged encoder's bytes.
    const auto g = typed_result(TurnOutcome::Completed, StopReason::ModelEog, StructureCheck::NotApplicable, "hello", 2, 1, 1);
    const auto [t, res] = through_worker(g);
    const auto d = p1::encode_final(res, t, true);
    std::array<std::uint8_t, 80> staged{};
    v2::encode_final(v2::final_from_result(res.typed, t.id), staged);
    ok = say(d.disposition == p1::FinalDisposition::Emit && d.payload == staged, "layout parity with the staged Final when flags are 0") && ok;
    // A Profile 1 Final with flags is not a staged Final: the staged validator rejects it.
    const auto [t2, res2] = [] {
        auto c = typed_result(TurnOutcome::Completed, StopReason::ModelEog, StructureCheck::NotApplicable, "hi", 1, 1, 1);
        c.history_committed = true;
        return through_worker(c);
    }();
    const auto d2 = p1::encode_final(res2, t2, true);
    v2::Final f2;
    ok = say(d2.disposition == p1::FinalDisposition::Emit && v2::decode_final(d2.payload.data(), d2.payload.size(), f2) == v2::Status::BadFinal,
             "staged decoder refuses a flagged Profile 1 Final") && ok;
    ok = say(v2::KnownFeatures == 0x3, "staged feature set unchanged (bit 4 unknown to it)") && ok;
    return ok;
}

bool qa001_worker_terminal_truth() {
    bool ok = true;
    // Witness W1: completion wins after a recorded cancel vs no cancel; payloads now differ.
    W::Result with_cancel, without;
    W::Ticket t1, t2;
    {
        Rig r; Gate& entry = r.entry; entry.arm();
        const auto t = r.submit("x");
        ok = say(entry.wait_reached(), "engine entered") && ok;
        ok = say(r.w->cancel(t) == CR::CancelRequested, "cancel recorded") && ok;
        entry.release();
        ok = say(ready(t), "settles") && ok;
        with_cancel = t.result.get(); t1 = t;
    }
    {
        Rig r;
        const auto t = r.submit("x");
        ok = say(ready(t), "settles") && ok;
        without = t.result.get(); t2 = t;
    }
    ok = say(with_cancel.origin == Origin::TypedEngine && without.origin == Origin::TypedEngine &&
             with_cancel.cancel_recorded == true && without.cancel_recorded == false, "payload carries the recorded flag") && ok;
    const auto f1 = p1::encode_final(with_cancel, t1, true), f2 = p1::encode_final(without, t2, true);
    ok = say(f1.disposition == p1::FinalDisposition::Emit && f2.disposition == p1::FinalDisposition::Emit &&
             u32(f1.payload, 36) == 1 && u32(f2.payload, 36) == 0, "Final bit 0 follows the payload, not status()") && ok;
    // Every exit path sets origin and a known recorded flag.
    {
        Rig r; r.acquire.arm();
        const auto pre = r.submit("obey:");
        ok = say(r.acquire.wait_reached(), "pre at barrier") && ok;
        (void) r.w->cancel(pre);
        const auto queued = r.submit("q1");
        (void) r.w->cancel(queued);
        r.acquire.release();
        const auto typed = r.submit("x");
        const auto thrown = r.submit("throw:failure");
        const auto record = r.w->submit_record("u", "a", false);
        ok = say(ready(typed) && ready(thrown) && ready(record), "earlier jobs settled before arming") && ok;
        r.acquire.arm();
        const auto hold = r.submit("hold");
        ok = say(r.acquire.wait_reached(), "hold at barrier") && ok;
        const auto shut = r.submit("q2");
        (void) r.w->request_stop(InferenceDispatchQueue::StopMode::DiscardPending);
        r.acquire.release();
        r.stop();
        const std::vector<std::pair<const char*, const W::Ticket*>> all = {{"pre-start", &pre}, {"queued", &queued}, {"typed", &typed},
            {"exception", &thrown}, {"record", &record}, {"hold", &hold}, {"shutdown", &shut}};
        for (const auto& [label, t] : all) {
            const auto res = t->result.get();
            ok = say(res.origin != Origin::Unknown && res.cancel_recorded.has_value(), std::string(label) + ": origin and flag set") && ok;
        }
    }
    // The payload does not depend on the 64-entry status ring: evict it and re-encode.
    {
        Rig r;
        const auto first = r.submit("x");
        ok = say(ready(first), "first settles") && ok;
        for (int i = 0; i < 70; ++i) { const auto t = r.submit("x"); ok = say(ready(t), "filler settles") && ok; }
        ok = say(!r.w->status(first).outcome_retained, "status ring evicted the first request") && ok;
        ok = say(p1::encode_final(first.result.get(), first, true).disposition == p1::FinalDisposition::Emit,
                 "Final still encodable from the immutable payload") && ok;
    }
    return ok;
}

// Runbook 002: a Result is this ticket's Final only when the worker that settled it and the
// ticket it settled are exactly the expected ones (DOT TicketBindingWitness, now GREEN).
bool qa001_ticket_origin_binding() {
    bool ok = true;
    {
        Rig r;
        const auto a = r.submit("first benign turn");
        ok = say(ready(a) && r.wait_retired(a.id), "A settled and retired") && ok;
        const auto b = r.submit("second benign turn");
        ok = say(ready(b) && r.wait_retired(b.id) && a.id != b.id && a.instance == b.instance, "B settled and retired, distinct ticket") && ok;
        const auto ra = a.result.get(), rb = b.result.get();
        ok = say(ra.settled_instance == a.instance && ra.settled_ticket == a.id && rb.settled_instance == b.instance &&
                 rb.settled_ticket == b.id, "worker records each settlement's identity") && ok;
        const auto own_a = p1::encode_final(ra, a, true), own_b = p1::encode_final(rb, b, true);
        ok = say(own_a.disposition == p1::FinalDisposition::Emit && u64(own_a.payload, 40) == a.id, "matched A emits, turn A") && ok;
        ok = say(own_b.disposition == p1::FinalDisposition::Emit && u64(own_b.payload, 40) == b.id, "matched B emits, turn B") && ok;
        if (closed(p1::encode_final(ra, b, true), "actual A paired with expected B")) std::cout << "wrong ticket: CloseWithoutFinal\n";
        else ok = false;
        ok = closed(p1::encode_final(rb, a, true), "actual B paired with expected A") && ok;
    }
    // A normalised (pre-engine) settlement binds the same way: its shape never bypasses identity.
    {
        Rig r; r.acquire.arm();
        const auto a = r.submit("hold");
        ok = say(r.acquire.wait_reached(), "A at barrier 1") && ok;
        const auto b = r.submit("queued");
        ok = say(r.w->cancel(b) == CR::CancelledBeforeStart, "B removed from the queue") && ok;
        const auto rb = b.result.get();
        ok = say(rb.origin == Origin::CancelledBeforeEngine && rb.settled_ticket == b.id, "queue removal records B's identity") && ok;
        ok = say(p1::encode_final(rb, b, false).disposition == p1::FinalDisposition::Emit, "B's own normalised Final emits") && ok;
        ok = closed(p1::encode_final(rb, a, false), "B's normalised settlement paired with expected A") && ok;
        r.acquire.release();
        ok = say(ready(a), "A completes") && ok;
        ok = say(p1::encode_final(a.result.get(), a, true).disposition == p1::FinalDisposition::Emit, "A's own completion emits") && ok;
        ok = closed(p1::encode_final(a.result.get(), b, true), "A's completion paired with expected B") && ok;
    }
    // A shutdown settlement also records its own identity (and still has no Final).
    {
        Rig r; r.acquire.arm();
        const auto a = r.submit("hold");
        ok = say(r.acquire.wait_reached(), "A at barrier 1") && ok;
        const auto b = r.submit("queued");
        ok = say(r.w->request_stop(InferenceDispatchQueue::StopMode::DiscardPending) == 1, "B discarded by stop") && ok;
        r.acquire.release();
        r.stop();
        const auto rb = b.result.get();
        ok = say(rb.origin == Origin::WorkerShutdown && rb.settled_instance == b.instance && rb.settled_ticket == b.id,
                 "shutdown settlement records B's identity") && ok;
        ok = closed(p1::encode_final(rb, b, false), "shutdown settlement has no Final") && ok;
        ok = say(a.result.get().settled_ticket == a.id, "A records its own identity") && ok;
    }
    return ok;
}

bool qa001_worker_instance_binding() {
    bool ok = true;
    Rig one, two;
    const auto t1 = one.submit("x");
    const auto t2 = two.submit("x");
    ok = say(ready(t1) && ready(t2), "both workers settle") && ok;
    ok = say(t1.id == 1 && t2.id == 1 && t1.instance != 0 && t2.instance != 0 && t1.instance != t2.instance,
             "same numeric ticket 1 on two workers with distinct instances") && ok;
    const auto r1 = t1.result.get(), r2 = t2.result.get();
    ok = say(r1.settled_instance == t1.instance && r2.settled_instance == t2.instance, "each Result names its own worker") && ok;
    const auto own1 = p1::encode_final(r1, t1, true), own2 = p1::encode_final(r2, t2, true);
    ok = say(own1.disposition == p1::FinalDisposition::Emit && own2.disposition == p1::FinalDisposition::Emit, "own bindings emit") && ok;
    if (closed(p1::encode_final(r1, t2, true), "worker one's ticket-1 Result with worker two's ticket 1")) std::cout << "wrong worker: CloseWithoutFinal\n";
    else ok = false;
    ok = closed(p1::encode_final(r2, t1, true), "worker two's ticket-1 Result with worker one's ticket 1") && ok;
    // Zero bindings never match, even zero against zero.
    W::Ticket no_instance = t1; no_instance.instance = 0;
    W::Ticket no_id = t1; no_id.id = 0;
    W::Ticket all_zero;
    W::Result unsettled = r1; unsettled.settled_instance = 0; unsettled.settled_ticket = 0;
    ok = closed(p1::encode_final(r1, no_instance, true), "expected instance 0") && ok;
    ok = closed(p1::encode_final(r1, no_id, true), "expected ticket 0") && ok;
    ok = closed(p1::encode_final(unsettled, t1, true), "Result with no settled identity") && ok;
    ok = closed(p1::encode_final(unsettled, all_zero, true), "zero identity against an all-zero expected ticket") && ok;
    W::Result no_worker = r1; no_worker.settled_instance = 0;
    W::Ticket no_worker_expected = t1; no_worker_expected.instance = 0;
    ok = closed(p1::encode_final(no_worker, no_worker_expected, true), "instance 0 on both sides with an equal ticket id") && ok;
    return ok;
}

// =============================================================================================
// NSH2-ARCH-002
// =============================================================================================

// Inert fake server connection loop (test only): one total order of events for one ticket,
// with owed CancelAcks reserved before the seal, uncommitted Progress dropped at the seal,
// then at most one Body, exactly one Final and an explicit directional ServerEnd. Worker and
// Final facts come from the real worker (cancel_observe) and the product encoder.
enum class Out { Accepted, Progress, CancelAck, Body, Final, End };
struct OutFrame {
    Out kind; std::uint32_t seq = 0; std::uint16_t status = 0; std::uint8_t phase = 0; std::uint32_t cancel_seq = 0;
    std::array<std::uint8_t, 80> final{};
};
struct FakeServer {
    W& w; W::Ticket ticket; std::array<std::uint8_t, 16> nonce;
    bool sealed = false, violated = false, progress_pending = false, final_written = false;
    std::uint32_t server_seq = 0, client_seq = 1;
    int cancels = 0, worker_calls = 0;
    std::vector<OutFrame> owed, transcript;
    FakeServer(W& worker, W::Ticket t, std::array<std::uint8_t, 16> n) : w(worker), ticket(std::move(t)), nonce(n) {
        transcript.push_back({Out::Accepted, server_seq++});
    }
    void cancel(std::uint32_t seq, std::array<std::uint8_t, 16> n, std::uint64_t ticket_id) {
        if (violated) return;   // a crossing Cancel after the Final (before the client Ack) is still drained
        if (seq != client_seq || ++cancels > 8 || n != nonce || ticket_id != ticket.id) { violated = true; return; }
        ++client_seq;
        if (sealed) return;   // crossing control: drained and counted, no ACK, no worker call
        const auto obs = w.cancel_observe(ticket.instance, ticket.id);
        ++worker_calls;
        const int status = sel_status(obs.result);
        const std::uint8_t ph = sel_phase(obs.phase);
        if (status == 0 || !p1::cancel_ack_pair_valid(static_cast<std::uint16_t>(status), ph)) { violated = true; return; }
        owed.push_back({Out::CancelAck, 0, static_cast<std::uint16_t>(status), ph, seq});
    }
    void progress_tick() { if (!sealed) progress_pending = true; }
    void commit_progress() {   // a Progress write starts: from now on it is committed
        if (progress_pending && !sealed && owed.empty()) { transcript.push_back({Out::Progress, server_seq++}); progress_pending = false; }
    }
    void settle() {   // the settlement event: seal, owed ACKs, Body, Final, End
        if (violated) return;
        sealed = true;
        progress_pending = false;   // uncommitted Progress is dropped, never owed
        for (auto f : owed) { f.seq = server_seq++; transcript.push_back(f); }
        owed.clear();
        const auto d = p1::encode_final(ticket.result.get(), ticket, true);
        if (d.disposition != p1::FinalDisposition::Emit) { violated = true; return; }   // adapter fault: no Final
        const std::uint32_t body = u32(d.payload, 24);
        if (body) transcript.push_back({Out::Body, server_seq++});
        OutFrame f{Out::Final, server_seq++}; f.final = d.payload; transcript.push_back(f);
        final_written = true;
        transcript.push_back({Out::End, 0});
    }
};

bool transcript_well_formed(const FakeServer& s, const std::string& label) {
    bool ok = !s.violated && !s.transcript.empty() && s.transcript.front().kind == Out::Accepted;
    std::uint32_t expect = 0; int finals = 0, bodies = 0; bool after_final = false;
    for (const auto& f : s.transcript) {
        if (f.kind == Out::End) { ok = ok && after_final; continue; }
        ok = ok && f.seq == expect++ && !after_final;
        if (f.kind == Out::Body) { ++bodies; ok = ok && finals == 0; }
        if (f.kind == Out::Final) { ++finals; after_final = true; }
        if (f.kind == Out::CancelAck) ok = ok && p1::cancel_ack_pair_valid(f.status, f.phase) && bodies == 0 && finals == 0;
    }
    ok = ok && finals == 1 && bodies <= 1 && s.transcript.back().kind == Out::End;
    return say(ok, label + ": transcript order (contiguous sequence, ACKs before Body, one Final, then End)");
}

bool arch002_accepted_lost() {
    bool ok = true;
    using AK = p1::AdmissionKnowledge; using ES = p1::EpochState;
    // Prompt may have been delivered, Accepted never arrived, connection lost.
    ok = say(p1::observe_epoch(ES::Known, {AK::Unknown, false, 0, false}) == ES::Uncertain,
             "Prompt sent, Accepted lost, connection closed: epoch Uncertain") && ok;
    ok = say(p1::observe_epoch(ES::Known, {AK::Admitted, false, 0, false}) == ES::Uncertain, "Accepted then loss: Uncertain") && ok;
    ok = say(p1::observe_epoch(ES::Known, {AK::NotAdmitted, false, 0, false}) == ES::Known, "nothing delivered: Known") && ok;
    ok = say(p1::observe_epoch(ES::Known, {AK::NotAdmitted, true, 2, false}) == ES::Known, "valid BadInput refusal: Known") && ok;
    // Why it matters: the real worker admitted and committed history although the client never
    // saw Accepted.
    Rig r;
    auto g = typed_result(TurnOutcome::Completed, StopReason::ModelEog, StructureCheck::NotApplicable, "answer", 2, 1, 1);
    g.history_committed = true; r.typed->script["q"] = g;
    const auto t = r.submit("q");
    ok = say(ready(t), "server-side ticket settles") && ok;
    const auto d = p1::encode_final(t.result.get(), t, true);
    ok = say(d.disposition == p1::FinalDisposition::Emit && (u32(d.payload, 36) & 2u) == 2u,
             "server committed history for a ticket the client cannot confirm") && ok;
    return ok;
}

bool arch002_refusal9_epoch() {
    bool ok = true;
    using AK = p1::AdmissionKnowledge; using ES = p1::EpochState;
    // A verified Final, then the client's Ack was lost: the client is Known; the server is not.
    auto state = p1::observe_epoch(ES::Known, {AK::Admitted, true, 0, false});
    ok = say(state == ES::Known, "verified Final with Ack lost: client still Known") && ok;
    // Next connection: the server refuses with diagnostic 9 (ticket 0, before admission).
    state = p1::observe_epoch(state, {AK::NotAdmitted, true, 9, false});
    ok = say(state == ES::Uncertain, "diagnostic 9 makes the client epoch Uncertain") && ok;
    ok = say(p1::observe_epoch(ES::Known, {AK::Unknown, true, 9, false}) == ES::Uncertain, "diagnostic 9 with unknown admission") && ok;
    ok = say(p1::observe_epoch(ES::Known, {AK::Admitted, true, 9, false}) == ES::Uncertain,
             "diagnostic 9 after an Accepted (contradictory): fails closed to Uncertain") && ok;
    for (std::uint8_t d : {std::uint8_t{2}, std::uint8_t{3}, std::uint8_t{4}})
        ok = say(p1::observe_epoch(ES::Known, {AK::NotAdmitted, true, d, false}) == ES::Known, "other refusal diagnostics stay Known") && ok;
    // Uncertainty persists through later ordinary valid exchanges.
    ok = say(p1::observe_epoch(ES::Uncertain, {AK::Admitted, true, 0, false}) == ES::Uncertain, "Uncertain persists") && ok;
    // History-unknown Final (normalised engine exception, flag bit 3) is also a trigger.
    Rig r;
    const auto t = r.submit("throw:failure");
    ok = say(ready(t), "exception settles") && ok;
    const auto d = p1::encode_final(t.result.get(), t, false);
    const bool unknown = d.disposition == p1::FinalDisposition::Emit && (u32(d.payload, 36) & 8u) == 8u;
    ok = say(unknown && p1::observe_epoch(ES::Known, {AK::Admitted, true, 0, unknown}) == ES::Uncertain,
             "history-unknown Final makes the epoch Uncertain") && ok;
    return ok;
}

bool arch002_ack_requires_end() {
    bool ok = true;
    // A validated Final with no positive server end by the receipt deadline: keep it, no Ack.
    auto d = p1::decide_receipt(true, false, false, true);
    ok = say(d.keep_final && !d.ack_eligible && !d.transport_violation, "no ServerEnd yet: keep Final, withhold Ack") && ok;
    d = p1::decide_receipt(true, false, false, false);
    ok = say(d.keep_final && !d.ack_eligible, "receipt deadline passed without ServerEnd: keep Final, no Ack") && ok;
    d = p1::decide_receipt(true, true, false, true);
    ok = say(d.keep_final && d.ack_eligible && !d.transport_violation, "Final + ServerEnd in the window: Ack") && ok;
    d = p1::decide_receipt(true, true, false, false);
    ok = say(d.keep_final && !d.ack_eligible, "ServerEnd after the receipt window: no Ack") && ok;
    d = p1::decide_receipt(false, true, false, true);
    ok = say(!d.keep_final && !d.ack_eligible, "no valid Final: nothing to keep or acknowledge") && ok;
    // Through the fake adapter: the Ack decision is taken only when the End event is seen.
    Rig r;
    const auto t = r.submit("x");
    ok = say(ready(t), "ticket settles") && ok;
    FakeServer srv(*r.w, t, {{1}});
    srv.settle();
    ok = transcript_well_formed(srv, "simple exchange") && ok;
    bool final_seen = false, acked = false;
    for (const auto& f : srv.transcript) {
        if (f.kind == Out::Final) { final_seen = true; ok = say(!p1::decide_receipt(true, false, false, true).ack_eligible, "Final alone does not permit the Ack") && ok; }
        if (f.kind == Out::End) acked = p1::decide_receipt(final_seen, true, false, true).ack_eligible;
    }
    ok = say(acked, "Ack permitted at the explicit ServerEnd") && ok;
    return ok;
}

bool arch002_trailing_preserves_final() {
    bool ok = true;
    auto d = p1::decide_receipt(true, false, true, true);
    ok = say(d.keep_final && !d.ack_eligible && d.transport_violation, "bytes after Final before End: Final kept, transcript invalid") && ok;
    d = p1::decide_receipt(true, true, true, true);
    ok = say(d.keep_final && !d.ack_eligible && d.transport_violation, "bytes after End: contradictory adapter transcript reported") && ok;
    d = p1::decide_receipt(false, false, true, true);
    ok = say(!d.keep_final && !d.ack_eligible && d.transport_violation, "trailing bytes without a valid Final") && ok;
    d = p1::decide_receipt(true, false, false, true);
    ok = say(d.keep_final && !d.transport_violation, "disconnect after Final without End: kept, not a violation") && ok;
    return ok;
}

bool arch002_crossing_ack_order() {
    bool ok = true;
    const std::array<std::uint8_t, 16> nonce{{7, 7, 7}};
    // Two Cancels before the seal: both ACKs owed and written before Body/Final; a Progress tick
    // that was never committed is dropped at the seal; a crossing Cancel after the seal gets
    // no ACK and no worker call but consumes its sequence.
    {
        Rig r; r.entry.arm();
        const auto t = r.submit("obey:pre");
        ok = say(r.entry.wait_reached(), "engine entered") && ok;
        FakeServer srv(*r.w, t, nonce);
        srv.cancel(1, nonce, t.id);
        srv.cancel(2, nonce, t.id);
        srv.progress_tick();
        r.entry.release();
        ok = say(ready(t), "ticket settles") && ok;
        srv.settle();
        srv.cancel(3, nonce, t.id);
        ok = transcript_well_formed(srv, "two Cancels then seal") && ok;
        std::vector<Out> kinds; for (const auto& f : srv.transcript) kinds.push_back(f.kind);
        ok = say(kinds == std::vector<Out>{Out::Accepted, Out::CancelAck, Out::CancelAck, Out::Body, Out::Final, Out::End},
                 "exact frame order") && ok;
        ok = say(srv.transcript[1].status == 1 && srv.transcript[1].phase == 2 && srv.transcript[1].cancel_seq == 1 &&
                 srv.transcript[2].status == 2 && srv.transcript[2].phase == 2 && srv.transcript[2].cancel_seq == 2,
                 "ACK (1,Running) for Cancel 1, (2,Running) for Cancel 2") && ok;
        ok = say(srv.worker_calls == 2 && srv.client_seq == 4, "crossing Cancel: no worker call, sequence consumed (next client seq 4)") && ok;
        ok = say((u32(srv.transcript[4].final, 36) & 1u) == 1u && srv.transcript[4].final[0] == 5, "Final Cancelled with recorded flag") && ok;
    }
    // Settled before the loop sealed: the ACK is (4, Finished), still before Body/Final.
    {
        Rig r;
        const auto t = r.submit("x");
        ok = say(ready(t) && r.wait_retired(t.id), "settled before the seal is processed") && ok;
        FakeServer srv(*r.w, t, nonce);
        srv.cancel(1, nonce, t.id);
        srv.settle();
        ok = transcript_well_formed(srv, "settled-before-seal") && ok;
        ok = say(srv.transcript.size() >= 2 && srv.transcript[1].kind == Out::CancelAck && srv.transcript[1].status == 4 &&
                 srv.transcript[1].phase == 3, "AlreadyFinished ACK (4,3) before Body") && ok;
        ok = say((u32(srv.transcript[3].final, 36) & 1u) == 0u, "terminal record not rewritten by the late Cancel") && ok;
    }
    // Committed Progress stays; ACK owed after it; violations stop the loop before any worker call.
    {
        Rig r; r.entry.arm();
        const auto t = r.submit("ignore");
        ok = say(r.entry.wait_reached(), "engine entered") && ok;
        FakeServer srv(*r.w, t, nonce);
        srv.progress_tick(); srv.commit_progress();
        srv.cancel(1, nonce, t.id);
        r.entry.release();
        ok = say(ready(t), "settles") && ok;
        srv.settle();
        std::vector<Out> kinds; for (const auto& f : srv.transcript) kinds.push_back(f.kind);
        ok = say(kinds == std::vector<Out>{Out::Accepted, Out::Progress, Out::CancelAck, Out::Body, Out::Final, Out::End},
                 "committed Progress kept, then owed ACK, Body, Final") && ok;
        FakeServer bad(*r.w, t, nonce);
        const std::array<std::uint8_t, 16> wrong{{9}};
        bad.cancel(1, wrong, t.id);
        ok = say(bad.violated && bad.worker_calls == 0, "wrong nonce: violation, no worker call") && ok;
        FakeServer many(*r.w, t, nonce);
        for (std::uint32_t i = 1; i <= 9; ++i) many.cancel(i, nonce, t.id);
        ok = say(many.violated && many.worker_calls == 8, "ninth Cancel is a violation") && ok;
        FakeServer gap(*r.w, t, nonce);
        gap.cancel(2, nonce, t.id);
        ok = say(gap.violated && gap.worker_calls == 0, "sequence gap: violation") && ok;
    }
    return ok;
}

bool arch002_fresh_epoch_no_replay() {
    bool ok = true;
    using AK = p1::AdmissionKnowledge; using ES = p1::EpochState;
    std::array<std::uint8_t, 16> a{{1, 2, 3}}, b{{4, 5, 6}}, zero{};
    ok = say(p1::adopt_fresh_epoch(a, b, true), "explicit reset to a different nonzero epoch") && ok;
    ok = say(!p1::adopt_fresh_epoch(a, a, true), "same epoch is not fresh") && ok;
    ok = say(!p1::adopt_fresh_epoch(a, zero, true), "zero epoch is not fresh") && ok;
    ok = say(!p1::adopt_fresh_epoch(a, b, false), "no automatic reset") && ok;
    // No observation ever returns an Uncertain epoch to Known.
    bool sticky = true;
    for (auto ak : {AK::NotAdmitted, AK::Unknown, AK::Admitted})
        for (bool fv : {false, true})
            for (std::uint8_t d = 0; d <= 9; ++d)
                for (bool hu : {false, true})
                    if (p1::observe_epoch(ES::Uncertain, {ak, fv, d, hu}) != ES::Uncertain) sticky = false;
    ok = say(sticky, "Uncertain is sticky across every observation") && ok;
    // No replay: after the loss the client sends nothing; only an explicit new epoch (a new
    // child/worker) runs a new Prompt, once.
    int old_calls = 0;
    {
        Rig r;
        const auto t = r.submit("q");
        ok = say(ready(t), "first exchange settles") && ok;
        auto state = p1::observe_epoch(ES::Known, {AK::Unknown, false, 0, false});
        ok = say(state == ES::Uncertain, "loss makes the epoch Uncertain") && ok;
        old_calls = r.typed->engine_calls();
    }
    ok = say(old_calls == 1, "the old epoch's engine ran exactly once (no automatic resubmission)") && ok;
    Rig fresh;
    ok = say(p1::adopt_fresh_epoch(a, b, true), "operator adopts the fresh epoch") && ok;
    const auto t2 = fresh.submit("new prompt");
    ok = say(ready(t2) && fresh.typed->engine_calls() == 1, "the fresh epoch runs the new Prompt once") && ok;
    return ok;
}

// ---- ARCH-002 runbook 002: composed portable admission, refusal and receipt (test-local) -------
// Inert in-memory model only: no router, network, OS, pipe or wire End frame. The existing
// epoch/receipt functions are called only with observations derived here from bytes and from
// receiver-side transcript evidence.

enum class PromptDisposition : std::uint8_t { Close, BadInput, UnsupportedProfile, Accept };
struct MockPeer { std::uint64_t instance; std::uint64_t subject; };

// R02 REF-6 pre-admission grammar on the complete Prompt payload; the first match decides.
// 1 length outside 1..max or not canonical UTF-8: Close (wire violation, no Final);
// 2 NUL, 3 leading U+FEFF, 4 C0 control other than TAB/LF/CR or DEL, 5 only ASCII space/TAB/
// CR/LF: BadInput; 6 first byte after leading ASCII space/TAB/CR/LF is '/': UnsupportedProfile;
// 7 otherwise Accept (slashes elsewhere are ordinary data).
PromptDisposition classify_prompt(std::string_view bytes, std::size_t max_prompt) noexcept {
    if (bytes.empty() || bytes.size() > max_prompt || !nanshe::core::valid_utf8(bytes)) return PromptDisposition::Close;
    for (const char c : bytes) if (c == '\0') return PromptDisposition::BadInput;
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF && static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF)
        return PromptDisposition::BadInput;
    for (const char c : bytes) {
        const auto b = static_cast<unsigned char>(c);
        if ((b < 0x20 && b != 0x09 && b != 0x0A && b != 0x0D) || b == 0x7F) return PromptDisposition::BadInput;
    }
    std::size_t i = 0;
    while (i < bytes.size() && (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n')) ++i;
    if (i == bytes.size()) return PromptDisposition::BadInput;
    if (bytes[i] == '/') return PromptDisposition::UnsupportedProfile;
    return PromptDisposition::Accept;
}

// Portable mock identity gate: exact, nonzero instance and subject, decided before any prompt
// or ticket. A test stand-in only; it is not process identity and claims no OS isolation.
bool peer_matches(MockPeer expected, MockPeer observed) noexcept {
    return expected.instance != 0 && expected.subject != 0 && observed.instance == expected.instance &&
           observed.subject == expected.subject;
}

// Exact byte validation of a pre-admission diagnostic-9 refusal Final: authenticated peer, no
// prior Accepted or Body, Refused / stop 13 / check NotRun / backend Unverified, every counter
// zero, diagnostic 9, flags 0, ticket 0 and the SHA-256 of the empty body.
bool decode_refusal9(const std::array<std::uint8_t, 80>& payload, bool authenticated, bool accepted_seen, bool body_seen) noexcept {
    if (!authenticated || accepted_seen || body_seen) return false;
    if (payload[0] != 3 || payload[1] != 13 || payload[2] != 2 || payload[3] != 3) return false;
    for (std::size_t at = 4; at <= 28; at += 4) if (u32(payload, at) != 0) return false;
    if (u32(payload, 32) != 9 || u32(payload, 36) != 0 || u64(payload, 40) != 0) return false;
    const std::uint8_t none = 0;
    const auto empty = salix::datapacket::sha256(&none, 0);
    return std::memcmp(&payload[48], empty.data(), 32) == 0;
}

// Receiver-side consumer of one bounded, sealed in-memory server transcript: at most one Final,
// then at most one directional End. Only this receiver's own End evidence can grant receipt.
// A second Final, any bytes after the Final, a duplicate End and an End with no Final before it
// are transport violations; a Final already validated stays usable, but receipt is withheld.
struct PortableTranscript {
    bool final_consumed = false, final_valid = false, end_seen = false, violation = false, history_unknown = false;
    std::uint8_t diagnostic = 0;
    void accept_final(bool valid, bool history_unknown_flag, std::uint8_t diag) {
        if (final_consumed || end_seen) { violation = true; return; }   // never a second Final, never after End
        final_consumed = true; final_valid = valid; history_unknown = history_unknown_flag; diagnostic = diag;
    }
    void server_end() {
        if (end_seen || !final_consumed) violation = true;   // duplicate End, or End contradicting a missing Final
        end_seen = true;
    }
    void server_extra() { violation = true; }
    p1::ReceiptDecision receipt(bool within_window) const noexcept {
        const bool positive_end = final_consumed && end_seen && !violation;
        return p1::decide_receipt(final_consumed && final_valid, positive_end, violation, within_window);
    }
};

// Independent receiver for the crossing fixture (runbook 003 extraction of the former local
// lambda): checks the actual ordered output frame by frame. Order means Accepted first, a
// contiguous server sequence, owed ACKs 1 and 2 (the fixture's two pre-seal Cancels) in order
// before the Body, at most one Body, then the Final; the Final is validated separately against
// the expected ticket.
bool consume_crossing_transcript(const std::vector<OutFrame>& tx, std::uint64_t expected_ticket, PortableTranscript& rx) {
    bool order = !tx.empty() && tx.front().kind == Out::Accepted, body = false;
    std::uint32_t seq = 0, last_cancel = 0;
    for (const auto& f : tx) {
        if (f.kind == Out::End) { rx.server_end(); continue; }
        if (rx.final_consumed || rx.end_seen) { rx.server_extra(); continue; }
        order = order && f.seq == seq++;
        if (f.kind == Out::CancelAck) {
            order = order && !body && p1::cancel_ack_pair_valid(f.status, f.phase) && f.cancel_seq == last_cancel + 1;
            last_cancel = f.cancel_seq;
        }
        if (f.kind == Out::Body) { order = order && !body; body = true; }
        if (f.kind == Out::Final) {
            const bool valid = u64(f.final, 40) == expected_ticket && (u32(f.final, 24) != 0) == body && f.final[0] == 5 &&
                               f.final[1] == 8 && (u32(f.final, 36) & 1u) == 1u;
            rx.accept_final(valid, (u32(f.final, 36) & 8u) != 0, static_cast<std::uint8_t>(u32(f.final, 32)));
        }
    }
    // Runbook 003: the order/owed-ACK verdict is part of the one receipt decision. An invalid
    // transcript is recorded as a transport violation here (never by the caller), so receipt is
    // withheld while a separately validated Final is still kept.
    const bool valid_order = order && last_cancel == 2;
    if (!valid_order) rx.server_extra();
    return valid_order;
}

bool arch002_mock_peer_grammar() {
    bool ok = true;
    using PD = PromptDisposition;
    const MockPeer gate{0x51, 0x1001};   // the mock gate's expected peer identity
    ok = say(peer_matches(gate, MockPeer{0x51, 0x1001}), "exact identity pair matches") && ok;
    ok = say(!peer_matches(gate, MockPeer{0x52, 0x1001}) && !peer_matches(gate, MockPeer{0x51, 0x1002}),
             "a different instance or subject does not match") && ok;
    ok = say(!peer_matches(MockPeer{0, 0}, MockPeer{0, 0}) && !peer_matches(MockPeer{0x51, 0}, MockPeer{0x51, 0}) &&
             !peer_matches(MockPeer{0, 0x1001}, MockPeer{0, 0x1001}), "zero identities never match") && ok;
    const std::size_t max = 64;
    struct Row { const char* label; std::string bytes; PD want; };
    const std::vector<Row> refusals = {
        {"empty", "", PD::Close},
        {"over max_prompt", std::string(65, 'a'), PD::Close},
        {"invalid UTF-8", std::string("\xC3\x28", 2), PD::Close},
        {"overlong UTF-8 NUL", std::string("\xC0\x80", 2), PD::Close},
        {"UTF-16 surrogate", std::string("\xED\xA0\x80", 3), PD::Close},
        {"NUL", std::string("a\0b", 3), PD::BadInput},
        {"leading BOM", std::string("\xEF\xBB\xBFhello"), PD::BadInput},
        {"C0 control BEL", std::string("a\x07"), PD::BadInput},
        {"C0 control ESC", std::string("\x1b[0m"), PD::BadInput},
        {"DEL", std::string("a\x7f"), PD::BadInput},
        {"whitespace only", std::string(" \t\r\n"), PD::BadInput},
        {"known command", std::string("/help"), PD::UnsupportedProfile},
        {"unknown command", std::string("/zzzz now"), PD::UnsupportedProfile},
        {"whitespace-prefixed command", std::string(" \t\r\n/research x"), PD::UnsupportedProfile},
    };
    const std::vector<Row> admitted = {
        {"exactly max_prompt", std::string(64, 'a'), PD::Accept},
        {"embedded slash", std::string("what is 3/4?"), PD::Accept},
        {"slash after an inner space", std::string("use a /tmp path"), PD::Accept},
        {"TAB, LF and CR inside text", std::string("line1\nline2\r\n\tend"), PD::Accept},
        {"BOM not leading", std::string("a\xEF\xBB\xBF"), PD::Accept},
        {"ordinary text", std::string("hello"), PD::Accept},
    };
    // Composed admission path: identity first (the prompt is never inspected for a wrong peer),
    // then the grammar; only Accept reaches the real worker.
    Rig r; int submissions = 0;
    auto admit = [&](MockPeer observed, const std::string& prompt) {
        std::pair<PD, W::Ticket> out{PD::Close, W::Ticket{}};
        if (!peer_matches(gate, observed)) return out;
        out.first = classify_prompt(prompt, max);
        if (out.first == PD::Accept) { ++submissions; out.second = r.submit(prompt); }
        return out;
    };
    for (const auto& row : refusals) {
        const auto [d, t] = admit(gate, row.bytes);
        ok = say(d == row.want && t.id == 0, std::string("grammar: ") + row.label) && ok;
    }
    for (const MockPeer wrong : {MockPeer{0x52, 0x1001}, MockPeer{0x51, 0x1002}, MockPeer{0, 0}}) {
        const auto [d, t] = admit(wrong, "hello");
        ok = say(d == PD::Close && t.id == 0, "wrong peer closes before the prompt is inspected") && ok;
    }
    ok = say(submissions == 0 && r.typed->engine_calls() == 0, "refusals and wrong peers: zero submissions, zero engine calls") && ok;
    std::uint64_t expected_id = 1;   // no refusal consumed a ticket (and none touched history)
    for (const auto& row : admitted) {
        const auto [d, t] = admit(gate, row.bytes);
        ok = say(d == row.want && t.id == expected_id++ && ready(t), std::string("admitted: ") + row.label) && ok;
        if (t.id) ok = say(p1::encode_final(t.result.get(), t, true).disposition == p1::FinalDisposition::Emit,
                           std::string("admitted turn has its own Final: ") + row.label) && ok;
    }
    ok = say(submissions == static_cast<int>(admitted.size()) && r.typed->engine_calls() == static_cast<int>(admitted.size()),
             "each admitted prompt submitted once") && ok;
    return ok;
}

bool arch002_refusal9_bytes() {
    bool ok = true;
    using AK = p1::AdmissionKnowledge; using ES = p1::EpochState;
    // Canonical pre-admission diagnostic-9 refusal as the fake server writes it.
    std::array<std::uint8_t, 80> canon{};
    canon[0] = 3; canon[1] = 13; canon[2] = 2; canon[3] = 3; canon[32] = 9;
    const std::uint8_t none = 0;
    const auto empty = salix::datapacket::sha256(&none, 0);
    std::memcpy(&canon[48], empty.data(), 32);
    ok = say(decode_refusal9(canon, true, false, false), "canonical authenticated refusal-9 decodes") && ok;
    // Integrated sequence: a real verified Final with End and receipt, the client's Ack lost in
    // transit, then the next connection's authenticated refusal-9.
    Rig r;
    const auto t = r.submit("q");
    ok = say(ready(t), "first turn settles") && ok;
    const auto d = p1::encode_final(t.result.get(), t, true);
    PortableTranscript first;
    first.accept_final(d.disposition == p1::FinalDisposition::Emit && u64(d.payload, 40) == t.id, (u32(d.payload, 36) & 8u) != 0,
                       static_cast<std::uint8_t>(u32(d.payload, 32)));
    first.server_end();
    ok = say(first.receipt(true).ack_eligible, "first exchange: receipt and Ack eligible") && ok;
    auto state = p1::observe_epoch(ES::Known, {AK::Admitted, first.final_valid, first.diagnostic, first.history_unknown});
    ok = say(state == ES::Known, "verified Final, Ack then lost: client Known") && ok;
    PortableTranscript second;
    const bool refusal = decode_refusal9(canon, true, false, false);
    second.accept_final(refusal, false, refusal ? std::uint8_t{9} : std::uint8_t{0});
    second.server_end();
    state = p1::observe_epoch(state, {AK::NotAdmitted, second.final_valid, second.diagnostic, second.history_unknown});
    ok = say(refusal && state == ES::Uncertain, "authentic refusal-9 after a verified Final and lost Ack: Uncertain") && ok;
    // Lost Accepted, then the refusal: Uncertain already and sticky.
    auto lost = p1::observe_epoch(ES::Known, {AK::Unknown, false, 0, false});
    lost = p1::observe_epoch(lost, {AK::NotAdmitted, refusal, 9, false});
    ok = say(lost == ES::Uncertain, "lost Accepted then refusal-9: Uncertain (sticky)") && ok;
    ok = say(r.typed->engine_calls() == 1, "no automatic re-submission after the loss or the refusal") && ok;
    // Wrong shape or context never establishes a valid refusal, and never a Known epoch.
    struct Mut { const char* label; std::size_t at; std::uint8_t value; bool flip; };
    const std::vector<Mut> muts = {
        {"outcome Failed", 0, 4, false}, {"stop 12", 1, 12, false}, {"check NotApplicable", 2, 1, false},
        {"backend Mock", 3, 4, false}, {"backend CPU", 3, 1, false}, {"prompt counter", 4, 1, false},
        {"sampled", 8, 1, false}, {"accepted", 12, 1, false}, {"emitted", 16, 1, false}, {"context", 20, 1, false},
        {"body_bytes", 24, 1, false}, {"slices", 28, 1, false}, {"diagnostic 8", 32, 8, false}, {"diagnostic high byte", 35, 1, false},
        {"flags bit 0", 36, 1, false}, {"flags bit 3", 36, 8, false}, {"ticket 1", 40, 1, false}, {"ticket high byte", 47, 1, false},
        {"digest first byte", 48, 1, true}, {"digest last byte", 79, 0x80, true},
    };
    for (const auto& m : muts) {
        auto bad = canon;
        bad[m.at] = m.flip ? static_cast<std::uint8_t>(bad[m.at] ^ m.value) : m.value;
        const bool valid = decode_refusal9(bad, true, false, false);
        const auto e = p1::observe_epoch(ES::Known, {AK::Unknown, valid, valid ? std::uint8_t{9} : std::uint8_t{0}, false});
        ok = say(!valid && e != ES::Known, std::string("wrong shape is no refusal and no Known epoch: ") + m.label) && ok;
    }
    ok = say(!decode_refusal9(canon, false, false, false), "unauthenticated bytes are no refusal") && ok;
    ok = say(!decode_refusal9(canon, true, true, false), "refusal after an Accepted is no refusal") && ok;
    ok = say(!decode_refusal9(canon, true, false, true), "refusal after a Body is no refusal") && ok;
    ok = say(p1::observe_epoch(ES::Known, {AK::Unknown, false, 0, false}) != ES::Known, "an undecodable reply never yields Known") && ok;
    return ok;
}

bool arch002_receipt_end_consumer() {
    bool ok = true;
    Rig r;
    const auto t = r.submit("x");
    ok = say(ready(t), "ticket settles") && ok;
    const auto d = p1::encode_final(t.result.get(), t, true);
    const bool verified = d.disposition == p1::FinalDisposition::Emit && u64(d.payload, 40) == t.id;
    ok = say(verified, "worker Final verified for its own ticket") && ok;
    // Script letters: F verified Final, f unverifiable Final, E directional End, X bytes.
    auto consume = [&](const std::string& script) {
        PortableTranscript rx;
        for (const char c : script) {
            if (c == 'F') rx.accept_final(verified, false, 0);
            if (c == 'f') rx.accept_final(false, false, 0);
            if (c == 'E') rx.server_end();
            if (c == 'X') rx.server_extra();
        }
        return rx;
    };
    struct Row { const char* script; bool keep, ack, violation; const char* label; };
    const std::vector<Row> rows = {
        {"FE", true, true, false, "verified Final then one End"},
        {"F", true, false, false, "missing End"},
        {"EF", false, false, true, "End before Final"},
        {"FEE", true, false, true, "duplicate End"},
        {"FX", true, false, true, "trailing content before End"},
        {"FEX", true, false, true, "content after End"},
        {"FF", true, false, true, "second Final"},
        {"fE", false, false, false, "unverifiable Final"},
        {"E", false, false, true, "End without any Final"},
        {"", false, false, false, "nothing received"},
    };
    for (const auto& row : rows) {
        const auto rec = consume(row.script).receipt(true);
        ok = say(rec.keep_final == row.keep && rec.ack_eligible == row.ack && rec.transport_violation == row.violation,
                 std::string("receipt: ") + row.label) && ok;
    }
    ok = say(!consume("FE").receipt(false).ack_eligible, "End after the receipt window: no Ack") && ok;
    // Exhaustive: over every script of up to three events, only exactly "FE" grants receipt.
    const std::string alphabet = "FfEX";
    int granted = 0, scripts = 0;
    std::vector<std::string> all = {""};
    for (int len = 1; len <= 3; ++len) {
        std::vector<std::string> next;
        for (const auto& prefix : all) if (static_cast<int>(prefix.size()) == len - 1) for (char c : alphabet) next.push_back(prefix + c);
        all.insert(all.end(), next.begin(), next.end());
    }
    for (const auto& sc : all) {
        ++scripts;
        if (consume(sc).receipt(true).ack_eligible) { ++granted; ok = say(sc == "FE", "only FE grants receipt, not " + sc) && ok; }
    }
    ok = say(scripts == 85 && granted == 1, "exactly one of 85 scripts grants receipt") && ok;
    return ok;
}

bool arch002_crossing_transcript_consumer() {
    bool ok = true;
    const std::array<std::uint8_t, 16> nonce{{7, 7, 7}};
    Rig r; r.entry.arm();
    const auto t = r.submit("obey:pre");
    ok = say(r.entry.wait_reached(), "engine entered") && ok;
    FakeServer srv(*r.w, t, nonce);
    srv.cancel(1, nonce, t.id);
    srv.cancel(2, nonce, t.id);
    srv.progress_tick();
    r.entry.release();
    ok = say(ready(t), "ticket settles") && ok;
    srv.settle();
    const std::size_t sealed_size = srv.transcript.size();
    srv.cancel(3, nonce, t.id);   // crossing control after the Final, before the client Ack
    ok = say(srv.transcript.size() == sealed_size && srv.worker_calls == 2 && srv.client_seq == 4 && !srv.violated,
             "crossing Cancel drained: no additional ACK, no worker call, sequence consumed") && ok;
    PortableTranscript rx;
    ok = say(consume_crossing_transcript(srv.transcript, t.id, rx), "receiver: Accepted, owed ACKs 1 and 2, Body, Final in order") && ok;
    const auto rec = rx.receipt(true);
    ok = say(rx.final_valid && rec.keep_final && rec.ack_eligible && !rec.transport_violation, "receiver grants receipt at the End") && ok;
    // The same transcript with a stray ACK after the Final: Final kept, no receipt.
    auto tampered = srv.transcript;
    tampered.insert(tampered.end() - 1, OutFrame{Out::CancelAck, static_cast<std::uint32_t>(sealed_size), 1, 2, 3});
    PortableTranscript rx2;
    (void) consume_crossing_transcript(tampered, t.id, rx2);
    const auto rec2 = rx2.receipt(true);
    ok = say(rec2.keep_final && !rec2.ack_eligible && rec2.transport_violation, "ACK after the Final: Final kept, no receipt") && ok;
    // A transcript cut before its End: Final kept, receipt withheld.
    auto cut = srv.transcript; cut.pop_back();
    PortableTranscript rx3;
    (void) consume_crossing_transcript(cut, t.id, rx3);
    ok = say(rx3.receipt(true).keep_final && !rx3.receipt(true).ack_eligible, "no End: Final kept, no receipt") && ok;
    return ok;
}

bool arch002_order_gates_receipt() {
    bool ok = true;
    // The genuine crossing transcript (two pre-seal Cancels, then settle).
    const std::array<std::uint8_t, 16> nonce{{7, 7, 7}};
    Rig r; r.entry.arm();
    const auto t = r.submit("obey:pre");
    ok = say(r.entry.wait_reached(), "engine entered") && ok;
    FakeServer srv(*r.w, t, nonce);
    srv.cancel(1, nonce, t.id);
    srv.cancel(2, nonce, t.id);
    r.entry.release();
    ok = say(ready(t), "ticket settles") && ok;
    srv.settle();
    const std::vector<OutFrame> tx = srv.transcript;
    const bool shape = tx.size() == 6 && tx[0].kind == Out::Accepted && tx[1].kind == Out::CancelAck && tx[2].kind == Out::CancelAck &&
                       tx[3].kind == Out::Body && tx[4].kind == Out::Final && tx[5].kind == Out::End;
    ok = say(shape, "genuine transcript: Accepted, ACK 1, ACK 2, Body, Final, End") && ok;
    if (!shape) return false;
    // Keeps the genuine Final and End and renumbers the remaining server frames contiguously.
    auto renumber = [](std::vector<OutFrame> v) {
        std::uint32_t n = 0;
        for (auto& f : v) if (f.kind != Out::End) f.seq = n++;
        return v;
    };
    struct Variant { const char* label; std::vector<OutFrame> frames; };
    auto missing_second = tx; missing_second.erase(missing_second.begin() + 2);
    auto missing_first = tx; missing_first.erase(missing_first.begin() + 1);
    auto ack_after_body = tx; std::swap(ack_after_body[2], ack_after_body[3]);
    auto accepted_late = tx; std::swap(accepted_late[0], accepted_late[1]);
    auto gap_all_owed = tx; for (std::size_t i = 3; i + 1 < gap_all_owed.size(); ++i) ++gap_all_owed[i].seq;
    auto duplicate_seq = tx; duplicate_seq[3].seq = duplicate_seq[2].seq;
    // 1. An ordinary missing owed acknowledgement (ACK 2) with a contiguous sequence.
    {
        PortableTranscript rx;
        const bool order = consume_crossing_transcript(renumber(missing_second), t.id, rx);
        const auto rec = rx.receipt(true);
        ok = say(!order && rx.final_valid, "missing owed ACK: order invalid, the genuine Final still valid") && ok;
        ok = say(!rec.ack_eligible && rec.transport_violation, "receipt withheld when owed acknowledgement is absent") && ok;
        ok = say(rec.keep_final, "missing owed ACK: the valid Final is kept") && ok;
    }
    // 2. Further invalid orders: the result stays valid, receipt never follows.
    const std::vector<Variant> invalid = {
        {"missing first owed ACK", renumber(missing_first)},
        {"benign out-of-order delivery (ACK after Body)", renumber(ack_after_body)},
        {"Accepted not first", renumber(accepted_late)},
        {"sequence gap (ACK 2 dropped, not renumbered)", missing_second},
        {"sequence gap with every owed ACK present", gap_all_owed},
        {"duplicate sequence number with every owed ACK present", duplicate_seq},
    };
    for (const auto& v : invalid) {
        PortableTranscript rx;
        const bool order = consume_crossing_transcript(v.frames, t.id, rx);
        const auto rec = rx.receipt(true);
        ok = say(!order && rx.final_valid && rec.keep_final && !rec.ack_eligible && rec.transport_violation,
                 std::string("order gates receipt, Final kept: ") + v.label) && ok;
    }
    // 3. The genuine ordered transcript with one End still grants receipt.
    {
        PortableTranscript rx;
        const bool order = consume_crossing_transcript(tx, t.id, rx);
        const auto rec = rx.receipt(true);
        ok = say(order && rec.keep_final && rec.ack_eligible && !rec.transport_violation, "valid ordered transcript: receipt granted") && ok;
    }
    return ok;
}

// =============================================================================================
// NSH2-SEC-002
// =============================================================================================

using RS = p1::ReuseState;
using TD = p1::TurnDeadlines;

bool sec002_future_not_retired() {
    bool ok = true;
    // Fake oracle (runbook RED witness): a ready future with retirement held, then a retirement
    // event for the wrong ticket, then the matching one.
    ok = say(p1::next_reuse(true, false, true, false, true) == RS::Held, "future ready, worker not retired: Held") && ok;
    ok = say(p1::next_reuse(true, false, true, false, true) == RS::Held, "wrong-ticket retirement leaves this ticket Held") && ok;
    ok = say(p1::next_reuse(true, true, true, false, true) == RS::Available, "matching retirement, history known, transport safe: Available") && ok;
    // Real worker: A's future is ready, but a newer ticket B retired since: A's retirement is
    // never inferred from B's, so the lease stays Held for A.
    Rig r;
    const auto a = r.submit("x");
    ok = say(ready(a) && r.wait_retired(a.id), "A settled and retired") && ok;
    ok = say(r.w->wait_retired(a, std::chrono::milliseconds(50)), "A's positive retirement observed") && ok;
    const auto b = r.submit("x");
    ok = say(ready(b) && r.wait_retired(b.id), "B settled and retired") && ok;
    const bool a_now = r.w->wait_retired(a, std::chrono::milliseconds(20));
    ok = say(!a_now, "older A is not inferred retired from newer B") && ok;
    ok = say(p1::next_reuse(true, a_now, true, false, true) == RS::Held, "so A's reuse decision is Held") && ok;
    return ok;
}

bool sec002_retire_ticket_match() {
    bool ok = true;
    Rig r; r.acquire.arm();
    const auto a = r.submit("obey:");
    ok = say(r.acquire.wait_reached(), "A at barrier 1") && ok;
    const auto b = r.submit("queued");
    ok = say(!r.w->wait_retired(a, std::chrono::milliseconds(20)), "A not retired while held") && ok;
    ok = say(r.w->cancel(b) == CR::CancelledBeforeStart, "B removed from the queue") && ok;
    ok = say(r.w->wait_retired(b, std::chrono::milliseconds(20)), "queue removal is a positive retirement of B") && ok;
    ok = say(!r.w->wait_retired(a, std::chrono::milliseconds(20)), "B's removal says nothing about A") && ok;
    r.acquire.release();
    ok = say(ready(a) && r.wait_retired(a.id), "A finishes (pre-start cancel path not used: A not cancelled)") && ok;
    ok = say(r.w->wait_retired(a, std::chrono::milliseconds(50)), "A retired after its own queue finish") && ok;
    // Invalid inputs.
    W::Ticket wrong = a; wrong.instance = a.instance + 1;
    W::Ticket zero = a; zero.id = 0;
    W::Ticket future_id = a; future_id.id = a.id + 50;
    ok = say(!r.w->wait_retired(wrong, std::chrono::milliseconds(20)), "another worker's ticket") && ok;
    ok = say(!r.w->wait_retired(zero, std::chrono::milliseconds(20)), "ticket id 0") && ok;
    ok = say(!r.w->wait_retired(future_id, std::chrono::milliseconds(20)), "never-issued id") && ok;
    ok = say(!r.w->wait_retired(a, std::chrono::milliseconds(0)) && !r.w->wait_retired(a, std::chrono::milliseconds(-5)),
             "nonpositive slice rejected") && ok;
    // A request discarded by shutdown never retires positively, and the stop wakes the wait.
    Rig s; s.acquire.arm();
    const auto h = s.submit("hold");
    ok = say(s.acquire.wait_reached(), "H at barrier 1") && ok;
    const auto d = s.submit("discard");
    ok = say(s.w->request_stop(InferenceDispatchQueue::StopMode::DiscardPending) == 1, "D discarded") && ok;
    ok = say(!s.w->wait_retired(d, std::chrono::milliseconds(100)), "discarded request is never retired") && ok;
    s.acquire.release();
    ok = say(ready(h) && s.wait_retired(h.id), "H completes and retires") && ok;
    s.w->stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);   // settles D (shutdown)
    ok = say(d.result.wait_for(std::chrono::seconds(0)) == std::future_status::ready &&
             d.result.get().origin == Origin::WorkerShutdown, "D settled by shutdown") && ok;
    ok = say(!s.w->wait_retired(d, std::chrono::milliseconds(20)), "settled-by-shutdown D is still not retired") && ok;
    ok = say(s.w->wait_retired(h, std::chrono::milliseconds(20)), "H, the last positive release, still reads retired") && ok;
    return ok;
}

bool sec002_seal_before_envelope() {
    bool ok = true;
    const std::uint64_t t0 = 1000;
    TD d = TD::at_connect(t0);
    ok = say(d.hello == 6000 && d.prompt == 11000 && d.receipt == 266000 && d.turn == TD::kNever, "connect deadlines") && ok;
    const std::uint64_t tp = 10999;
    ok = say(p1::deadline_open(tp, d.prompt), "Prompt complete before T0+10 s") && ok;
    d.prompt_complete(tp);
    ok = say(d.accepted == tp + 5000 && d.turn == tp + 240000 && d.delivery == tp + 250000 && d.settlement == tp + 250000,
             "Accepted 5 s, turn 240 s, delivery cap 250 s, settlement after the turn deadline + 10 s") && ok;
    // Seal before the cap: delivery = seal + 10 s, never past the cap.
    TD early = d; early.sealed(tp + 100000);
    ok = say(early.delivery == tp + 110000, "early seal: delivery seal + 10 s") && ok;
    TD late = d; late.sealed(tp + 245000);
    ok = say(late.delivery == tp + 250000, "late seal: delivery clamped to Tprompt + 250 s") && ok;
    TD past = d; past.sealed(tp + 251000);
    ok = say(!p1::deadline_open(tp + 251000, past.delivery), "seal after the cap: no Final may be written") && ok;
    // Receipt: Final + 5 s, never past T0 + 265 s.
    TD r1 = late; r1.final_written(tp + 249000);
    ok = say(r1.receipt == tp + 254000, "receipt Final + 5 s") && ok;
    TD r2 = late; r2.final_written(263000);
    ok = say(r2.receipt == 266000, "receipt clamped to T0 + 265 s") && ok;
    ok = say(r2.receipt - t0 == 265000, "total envelope 265 s from connect") && ok;
    // Saturation, no wraparound.
    TD sat = TD::at_connect(TD::kNever - 2000);
    ok = say(sat.hello == TD::kNever - 2000 + 5000 || sat.hello == TD::kNever, "saturating addition") && ok;
    ok = say(sat.hello >= TD::kNever - 2000 && sat.prompt == TD::kNever && sat.receipt == TD::kNever, "no wraparound") && ok;
    return ok;
}

bool sec002_tie_at_deadline() {
    bool ok = true;
    ok = say(!p1::deadline_open(5000, 5000) && p1::deadline_open(4999, 5000), "half-open: equality is late") && ok;
    TD d = TD::at_connect(0);
    ok = say(!p1::deadline_open(10000, d.prompt), "a Prompt complete exactly at T0 + 10 s is too late") && ok;
    d.prompt_complete(9000);
    ok = say(!p1::deadline_open(d.accepted, d.accepted), "Accepted exactly at Tprompt + 5 s is late") && ok;
    // Earliest due deadline wins at equality: a settlement trigger at the same instant as the
    // turn deadline cannot extend the settlement cutoff past turn + 10 s.
    TD e = d;
    e.settlement_trigger(e.turn);
    ok = say(e.settlement == d.turn + 10000, "trigger at the turn deadline: cutoff unchanged") && ok;
    // First trigger wins; later triggers never reset it.
    TD f = d;
    f.settlement_trigger(20000);
    ok = say(f.settlement == 30000, "first trigger (Cancel at 20 s) sets the cutoff") && ok;
    f.settlement_trigger(25000);
    ok = say(f.settlement == 30000, "a later trigger does not move it") && ok;
    // Fake event order: at the same tick, the deadline is processed before the I/O event, and a
    // later event cannot regain admission once the deadline expired.
    struct Ev { std::uint64_t at; int kind; };   // kind 0 = deadline, 1 = Accepted written
    std::vector<Ev> evs = {{d.accepted, 1}, {d.accepted, 0}};
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& x, const Ev& y) { return x.at < y.at || (x.at == y.at && x.kind < y.kind); });
    bool admitted = false, expired = false;
    for (const auto& ev : evs) {
        if (ev.kind == 0 && !admitted) expired = true;
        if (ev.kind == 1 && !expired && p1::deadline_open(ev.at, d.accepted)) admitted = true;
    }
    ok = say(expired && !admitted, "deadline wins the tie; the Accepted write cannot regain admission") && ok;
    return ok;
}

bool sec002_cancel_click_clock() {
    bool ok = true;
    // Client fixture: Stop click before Accepted starts only the UI clock; one Cancel after a
    // valid cancellable Accepted; "Stop not confirmed" at click + 5 s (half-open), nonterminal.
    struct Client {
        std::uint64_t click = TD::kNever; bool accepted = false, cancel_sent = false, final_seen = false;
        int cancels = 0;
        void on_click(std::uint64_t t) { if (final_seen) return; if (click == TD::kNever) click = t; maybe_send(); }
        void on_accepted(bool cancellable) { accepted = cancellable; maybe_send(); }
        void maybe_send() { if (click != TD::kNever && accepted && !cancel_sent && !final_seen) { cancel_sent = true; ++cancels; } }
        bool notice(std::uint64_t now) const { return click != TD::kNever && !final_seen && !p1::deadline_open(now, click + 5000); }
    };
    Client c;
    c.on_click(1000);
    ok = say(c.cancels == 0 && c.click == 1000, "click before Accepted: UI timer only, no Cancel") && ok;
    c.on_click(1500);
    ok = say(c.click == 1000, "a second click does not restart the clock") && ok;
    c.on_accepted(true);
    ok = say(c.cancels == 1, "Accepted: exactly one Cancel") && ok;
    c.on_click(2000);
    ok = say(c.cancels == 1, "no second Cancel") && ok;
    ok = say(!c.notice(5999) && c.notice(6000), "Stop-not-confirmed exactly at click + 5 s (from the click, not the ACK)") && ok;
    c.final_seen = true;
    ok = say(!c.notice(7000), "a later valid Final wins over the nonterminal notice") && ok;
    Client after; after.final_seen = true; after.on_click(10); after.on_accepted(true);
    ok = say(after.cancels == 0, "click after the Final sends nothing") && ok;
    Client noncancel; noncancel.on_click(10); noncancel.on_accepted(false);
    ok = say(noncancel.cancels == 0, "non-cancellable Accepted: no Cancel") && ok;
    // Server side: the first valid Cancel is a settlement trigger at its processing time.
    TD d = TD::at_connect(0); d.prompt_complete(1000);
    d.settlement_trigger(3000);
    ok = say(d.settlement == 13000, "server settlement clock starts at the processed Cancel") && ok;
    // Composition with the real worker: the Cancel sent after Accepted is acknowledged (1,1).
    Rig r; r.acquire.arm();
    const auto t = r.submit("obey:");
    ok = say(r.acquire.wait_reached(), "ticket held") && ok;
    const auto obs = r.w->cancel_observe(t.instance, t.id);
    ok = say(p1::cancel_ack_pair_valid(static_cast<std::uint16_t>(sel_status(obs.result)), sel_phase(obs.phase)), "ACK pair legal") && ok;
    r.acquire.release();
    ok = say(ready(t), "settles") && ok;
    return ok;
}

bool sec002_quarantine_monitor_stop() {
    bool ok = true;
    // Reuse gating: quarantine dominates; transport retirement cannot clear it; history unknown
    // is Unavailable; an unretired transport keeps the slot Held.
    ok = say(p1::next_reuse(true, true, true, true, true) == RS::Quarantined, "quarantine not cleared by transport retirement") && ok;
    ok = say(p1::next_reuse(true, true, false, false, true) == RS::Unavailable, "history unknown: Unavailable") && ok;
    ok = say(p1::next_reuse(true, true, true, false, false) == RS::Held, "transport not retired: slot Held") && ok;
    ok = say(p1::next_reuse(false, false, true, false, true) == RS::Held, "not settled: Held") && ok;
    // One controller-owned monitor over a non-cooperating backend: bounded slices make progress,
    // the settlement cutoff on the fake clock quarantines, stop wakes and joins; no detach.
    Rig r; r.entry.arm();
    const auto t = r.submit("ignore");
    ok = say(r.entry.wait_reached(), "backend stuck at entry") && ok;
    std::atomic<bool> stop{false}; std::atomic<int> slices{0}; std::atomic<bool> retired{false};
    std::thread monitor([&] {
        while (!stop.load()) {
            if (r.w->wait_retired(t, std::chrono::milliseconds(100))) { retired = true; break; }
            ++slices;
        }
    });
    // Bounded progress: wait for at least two completed slices (each returns within the clamp).
    const auto started = std::chrono::steady_clock::now();
    while (slices.load() < 2 && std::chrono::steady_clock::now() - started < kBound) std::this_thread::yield();
    ok = say(slices.load() >= 2 && !retired.load(), "monitor makes bounded progress while not retired") && ok;
    // A requested 60 s slice is clamped: it returns, still not retired, well within the bound.
    const auto t1 = std::chrono::steady_clock::now();
    const bool long_wait = r.w->wait_retired(t, std::chrono::seconds(60));
    ok = say(!long_wait && std::chrono::steady_clock::now() - t1 < std::chrono::seconds(2), "slice clamped (60 s request returned)") && ok;
    // Fake clock: Cancel at 3 s, nothing retires by the 13 s cutoff -> Quarantined.
    TD d = TD::at_connect(0); d.prompt_complete(1000); d.settlement_trigger(3000);
    const bool quarantined = !p1::deadline_open(13000, d.settlement) && !retired.load();
    ok = say(quarantined && p1::next_reuse(true, false, true, quarantined, true) == RS::Quarantined, "quarantined at the cutoff") && ok;
    // Stop: cooperative stop flag plus the worker's stop wake; the join completes in bounded time.
    stop = true;
    (void) r.w->request_stop(InferenceDispatchQueue::StopMode::DiscardPending);
    auto joined = std::async(std::launch::async, [&] { monitor.join(); });
    ok = say(joined.wait_for(kBound) == std::future_status::ready, "monitor joined after stop (no detach)") && ok;
    if (monitor.joinable()) { r.entry.open(); monitor.join(); }
    r.entry.release();
    ok = say(ready(t), "backend released; ticket settles") && ok;
    return ok;
}

// ---- SEC-002 runbook 002: portable supervisor, event order and stop-wake spy (test-local) -------

// Runbook 003: each side's events carry their own clock domain; ticks of different domains have
// independent origins and are never compared or ordered against each other.
enum class PortableClockDomain : std::uint8_t { Server, Client };

struct PortableEvent { std::uint64_t tick; std::uint64_t sequence; bool deadline; PortableClockDomain domain; };

// Controller for one inert portable session over one real worker. It holds the exact instance
// and ticket from submission until both positive retirements (worker and transport) are
// consumed, refuses any further submission before that, keeps quarantine and unknown history
// sticky, applies each side's deadlines only in that side's clock domain, and owns its monitor thread
// (stopped and joined, never detached; no engine hard-stop).
struct PortableSupervisor {
    W* worker = nullptr;
    bool holding = false, quarantined = false, history_unavailable = false, stopped = false;
    std::uint64_t held_instance = 0, held_ticket = 0;
    int consumed = 0;
    // Server clock (connect T0) and client clock (its own origin): separate TurnDeadlines.
    TD server{}, client{};
    std::uint64_t stop_notice_at = TD::kNever;
    bool accepted = false, final_written = false, receipt = false, client_final = false, client_ack = false;
    bool accepted_expired = false, delivery_expired = false, receipt_expired = false, client_final_expired = false,
         client_ack_expired = false, stop_notice = false;
    // Monitor: controller-owned; its virtual wait is released only by an observed stop wake.
    std::thread monitor;
    std::mutex m; std::condition_variable cv;
    bool stop_requested = false, parked = false, wake_observed = false, abort = false, watchdog = false, retired_seen = false;
    int wake_observations = 0;

    // Consumes one positive proof for exactly the held instance and ticket. Runbook 003: worker
    // proof exists only with a bound (non-null) worker and only from that worker's own
    // wait_retired for the held identity; proof starts false, so a supplied true never passes
    // through. worker_retired (the caller's wait_retired outcome) is necessary, never sufficient.
    // Unknown history and quarantine stay unavailable whatever retirement says; the decision is
    // p1::next_reuse.
    bool consume_retirement(const W::Ticket& t, bool settled, bool worker_retired, bool io_retired, bool history_known) noexcept {
        if (!holding || t.id == 0 || t.instance != held_instance || t.id != held_ticket) return false;
        if (!history_known) history_unavailable = true;
        bool proof = false;
        if (worker != nullptr && worker_retired) {
            try {
                W::Ticket held; held.instance = held_instance; held.id = held_ticket;
                proof = worker->wait_retired(held, std::chrono::milliseconds(1));
            } catch (...) { proof = false; }
        }
        if (p1::next_reuse(settled, proof, !history_unavailable, quarantined, io_retired) != p1::ReuseState::Available) return false;
        holding = false; ++consumed;
        return true;
    }
    bool may_submit() const noexcept { return !holding && !quarantined && !history_unavailable && !stopped; }
    // Runbook 003: a tick is meaningful only in its own clock domain. Server ticks update only
    // Accepted/delivery/receipt expiry and the sticky settlement quarantine; client ticks update
    // only client Final/Ack expiry and the nonterminal Stop notice.
    void apply_deadline(PortableClockDomain domain, std::uint64_t tick) noexcept {
        if (domain == PortableClockDomain::Server) {
            if (!accepted && !p1::deadline_open(tick, server.accepted)) accepted_expired = true;
            if (!final_written && !p1::deadline_open(tick, server.delivery)) delivery_expired = true;
            if (final_written && !receipt && !p1::deadline_open(tick, server.receipt)) receipt_expired = true;
            if (holding && !p1::deadline_open(tick, server.settlement)) quarantined = true;      // sticky
        } else {
            if (!client_final && !p1::deadline_open(tick, client.delivery)) client_final_expired = true;
            if (client_final && !client_ack && !p1::deadline_open(tick, client.receipt)) client_ack_expired = true;
            if (!client_final && !p1::deadline_open(tick, stop_notice_at)) stop_notice = true;   // nonterminal
        }
    }
    void stop_monitor() noexcept {
        try {
            { std::lock_guard<std::mutex> l(m); stop_requested = true; }
            if (worker) (void) worker->request_stop(InferenceDispatchQueue::StopMode::DiscardPending);
            if (monitor.joinable()) monitor.join();
        } catch (...) {}
        stopped = true;
    }
};

bool sec002_proof_before_next_submit() {
    bool ok = true;
    Rig r, other;
    PortableSupervisor sup; sup.worker = r.w.get();
    auto submit = [&](const std::string& p) {
        W::Ticket t;
        if (!sup.may_submit()) return t;
        t = r.submit(p);
        sup.holding = true; sup.held_instance = t.instance; sup.held_ticket = t.id;
        return t;
    };
    const auto slice = std::chrono::milliseconds(20);
    r.entry.arm();
    const auto a = submit("a");
    ok = say(a.id == 1 && r.entry.wait_reached(), "A submitted and held by the controller") && ok;
    ok = say(!sup.may_submit() && submit("extra").id == 0, "extra submission refused while A is held") && ok;
    ok = say(!sup.consume_retirement(a, false, r.w->wait_retired(a, slice), true, true), "transport-only proof leaves Held") && ok;
    ok = say(!sup.consume_retirement(a, false, true, true, true), "a mutated caller boolean is not worker proof") && ok;
    r.entry.release();
    ok = say(ready(a) && r.wait_retired(a.id), "A settled and retired") && ok;
    // Another worker's real proof for the same numeric ticket 1, and a never-issued ticket.
    const auto o = other.submit("o");
    ok = say(ready(o) && other.wait_retired(o.id) && o.id == a.id && o.instance != a.instance, "other worker's ticket 1 retired") && ok;
    ok = say(!sup.consume_retirement(o, true, other.w->wait_retired(o, slice), true, true), "wrong-worker proof leaves Held") && ok;
    W::Ticket wrong = a; wrong.id = a.id + 1;
    ok = say(!sup.consume_retirement(wrong, true, r.w->wait_retired(wrong, slice), true, true), "wrong-ticket proof leaves Held") && ok;
    const bool proof = r.w->wait_retired(a, slice);
    ok = say(proof && !sup.consume_retirement(a, true, proof, false, true), "worker proof without transport retirement leaves Held") && ok;
    ok = say(!sup.may_submit(), "still Held after partial proofs") && ok;
    ok = say(sup.consume_retirement(a, true, r.w->wait_retired(a, slice), true, true) && sup.consumed == 1 && sup.may_submit(),
             "paired same-A proof consumed once: next submission permitted") && ok;
    ok = say(!sup.consume_retirement(a, true, r.w->wait_retired(a, slice), true, true) && sup.consumed == 1, "a proof is consumed once") && ok;
    // B: unknown history stays unavailable whatever retirement says.
    const auto b = submit("b");
    ok = say(b.id == 2 && ready(b) && r.wait_retired(b.id), "B submitted, settled and retired") && ok;
    ok = say(!sup.consume_retirement(b, true, r.w->wait_retired(b, slice), true, false) && !sup.may_submit(),
             "history unknown: unavailable despite both retirements") && ok;
    ok = say(!sup.consume_retirement(b, true, r.w->wait_retired(b, slice), true, true) && !sup.may_submit(),
             "unknown history stays unavailable (sticky)") && ok;
    // Latest-only retirement: a newer ticket E on the same worker (submitted outside this
    // controller) retires after the held D. D's proof is then gone; a caller's true is re-checked
    // and rejected, so the controller stays Held (fail closed) instead of trusting the boolean.
    {
        Rig z;
        PortableSupervisor zs; zs.worker = z.w.get();
        const auto dd = z.submit("d");
        zs.holding = true; zs.held_instance = dd.instance; zs.held_ticket = dd.id;
        ok = say(ready(dd) && z.wait_retired(dd.id), "D settled and retired") && ok;
        const auto ee = z.submit("e");
        ok = say(ready(ee) && z.wait_retired(ee.id), "a newer ticket E retired on the same worker") && ok;
        ok = say(!z.w->wait_retired(dd, slice), "D's retirement is no longer observable (latest-only)") && ok;
        ok = say(!zs.consume_retirement(dd, true, true, true, true) && !zs.may_submit(),
                 "negative control: a caller's true for D is re-checked and rejected (Held)") && ok;
    }
    // C on a fresh controller: the settlement cutoff passes while held; a late proof never clears it.
    Rig q;
    PortableSupervisor qs; qs.worker = q.w.get();
    qs.server = TD::at_connect(0); qs.server.prompt_complete(1000); qs.server.settlement_trigger(3000);   // cutoff 13000
    q.entry.arm();
    const auto c = q.submit("c");
    qs.holding = true; qs.held_instance = c.instance; qs.held_ticket = c.id;
    ok = say(q.entry.wait_reached(), "C held in the engine") && ok;
    qs.apply_deadline(PortableClockDomain::Server, 12999);
    ok = say(!qs.quarantined, "before the settlement cutoff: not quarantined") && ok;
    qs.apply_deadline(PortableClockDomain::Server, 13000);
    ok = say(qs.quarantined && !qs.may_submit(), "at the cutoff with no proof: Quarantined") && ok;
    q.entry.release();
    ok = say(ready(c) && q.wait_retired(c.id), "C settles and retires late") && ok;
    ok = say(!qs.consume_retirement(c, true, q.w->wait_retired(c, slice), true, true) && qs.quarantined && !qs.may_submit(),
             "late paired proof cannot clear Quarantined") && ok;
    return ok;
}

bool sec002_deadline_dispatch() {
    bool ok = true;
    enum Kind : std::uint64_t { Accepted = 1, FinalWrite, AckIn, ClientFinal, ClientAck };
    constexpr PortableClockDomain S = PortableClockDomain::Server, C = PortableClockDomain::Client;
    auto io = [](PortableSupervisor& s, PortableClockDomain domain, std::uint64_t kind, std::uint64_t tick) {
        const bool server_kind = kind == Accepted || kind == FinalWrite || kind == AckIn;
        if (server_kind != (domain == PortableClockDomain::Server)) return;   // an I/O kind acts only in its own domain
        if (kind == Accepted && !s.accepted_expired && !s.accepted) s.accepted = true;
        if (kind == FinalWrite && !s.delivery_expired && !s.final_written) { s.final_written = true; s.server.final_written(tick); }
        if (kind == AckIn && s.final_written && !s.receipt_expired && !s.receipt) s.receipt = true;
        if (kind == ClientFinal && !s.client_final_expired && !s.client_final) { s.client_final = true; s.client.final_written(tick); }
        if (kind == ClientAck && s.client_final && !s.client_ack_expired && !s.client_ack) s.client_ack = true;
    };
    // The event's sequence carries the I/O kind for non-deadline events.
    // Runbook 003: the list is partitioned by clock domain first; each domain is then ordered on
    // its own clock only (tick, every deadline before any I/O at that tick, then sequence). Raw
    // ticks of different domains are never compared. Arrival order never matters.
    auto dispatch = [&](PortableSupervisor& s, const std::vector<PortableEvent>& evs) {
        for (const PortableClockDomain domain : {S, C}) {
            std::vector<PortableEvent> lane;
            for (const auto& e : evs) if (e.domain == domain) lane.push_back(e);
            std::stable_sort(lane.begin(), lane.end(), [](const PortableEvent& a, const PortableEvent& b) {
                if (a.tick != b.tick) return a.tick < b.tick;
                if (a.deadline != b.deadline) return a.deadline;
                return a.sequence < b.sequence;
            });
            for (const auto& e : lane) { if (e.deadline) s.apply_deadline(domain, e.tick); else io(s, domain, e.sequence, e.tick); }
        }
    };
    auto session = [](PortableSupervisor& s) {
        s.server = TD::at_connect(1000); s.server.prompt_complete(4000);   // accepted 9000, turn 244000, delivery cap 254000
        s.client = TD::at_connect(50); s.client.prompt_complete(70);       // client clock: Final deadline 250070
    };
    {   // Accepted at its deadline: expiry first, even with the I/O listed first; one tick early is valid.
        PortableSupervisor s; session(s);
        ok = say(s.server.accepted == 9000 && s.server.turn == 244000, "server Accepted 5 s, turn 240 s") && ok;
        dispatch(s, {{9000, Accepted, false, S}, {9000, 100, true, S}});
        ok = say(s.accepted_expired && !s.accepted, "Accepted at the deadline tick loses to expiry (reversed input)") && ok;
        dispatch(s, {{9500, Accepted, false, S}});
        ok = say(!s.accepted, "post-expiry Accepted never restores admission") && ok;
        PortableSupervisor e; session(e);
        dispatch(e, {{8999, Accepted, false, S}, {9000, 100, true, S}});
        ok = say(e.accepted && !e.accepted_expired, "Accepted one tick early is accepted") && ok;
    }
    {   // Server Final write at the delivery deadline, then the receipt deadline for the Ack.
        PortableSupervisor s; session(s); s.accepted = true; s.server.sealed(100000);
        ok = say(s.server.delivery == 110000, "delivery = min(seal + 10 s, prompt + 250 s)") && ok;
        dispatch(s, {{110000, FinalWrite, false, S}, {110000, 100, true, S}});
        ok = say(s.delivery_expired && !s.final_written, "Final at the delivery tick loses to expiry") && ok;
        PortableSupervisor f; session(f); f.accepted = true; f.server.sealed(100000);
        dispatch(f, {{109999, FinalWrite, false, S}, {110000, 100, true, S}});
        ok = say(f.final_written && f.server.receipt == 114999, "Final one tick early; receipt = min(Final + 5 s, connect + 265 s)") && ok;
        dispatch(f, {{114999, AckIn, false, S}, {114999, 100, true, S}});
        ok = say(f.receipt_expired && !f.receipt, "Ack at the receipt tick loses to expiry") && ok;
        PortableSupervisor g; session(g); g.accepted = true; g.server.sealed(100000);
        dispatch(g, {{109999, FinalWrite, false, S}, {114998, AckIn, false, S}, {114999, 100, true, S}});
        ok = say(g.receipt && !g.receipt_expired, "Ack one tick early is received") && ok;
        dispatch(g, {{200000, FinalWrite, false, S}});
        g.server.final_written(200000); g.server.sealed(200000);
        ok = say(g.server.receipt == 114999 && g.server.delivery == 110000, "duplicate Final or seal never extends the server envelope") && ok;
        PortableSupervisor late; session(late); late.accepted = true; late.server.sealed(252000);
        ok = say(late.server.delivery == 254000, "late seal: delivery capped at prompt + 250 s") && ok;
        PortableSupervisor cap; session(cap); cap.accepted = true; cap.server.sealed(253000);
        dispatch(cap, {{253999, FinalWrite, false, S}, {254000, 100, true, S}});
        ok = say(cap.final_written && cap.server.receipt == 258999, "latest valid Final: receipt = Final + 5 s (< connect + 265 s)") && ok;
        TD bound = TD::at_connect(1000); bound.final_written(262000);   // unreachable through valid timing; the cap still holds
        ok = say(bound.receipt == 266000, "receipt never later than connect + 265 s") && ok;
    }
    {   // Client clock: Final deadline send-complete + 250 s; Ack cap Final + 5 s; Stop notice click + 5 s.
        PortableSupervisor s; session(s);
        ok = say(s.client.delivery == 250070, "client Final deadline = send-complete + 250 s on the client clock") && ok;
        dispatch(s, {{250070, ClientFinal, false, C}, {250070, 100, true, C}});
        ok = say(s.client_final_expired && !s.client_final, "client Final at its deadline loses to expiry") && ok;
        dispatch(s, {{260000, ClientFinal, false, C}});
        ok = say(!s.client_final, "post-expiry Final never restores the client envelope") && ok;
        PortableSupervisor c; session(c);
        dispatch(c, {{250069, ClientFinal, false, C}, {250070, 100, true, C}});
        ok = say(c.client_final && c.client.receipt == 255069, "client Final one tick early; Ack cap Final + 5 s") && ok;
        dispatch(c, {{255069, ClientAck, false, C}, {255069, 100, true, C}});
        ok = say(c.client_ack_expired && !c.client_ack, "client Ack at its cap loses to expiry") && ok;
        PortableSupervisor k; session(k);
        dispatch(k, {{250069, ClientFinal, false, C}, {255068, ClientAck, false, C}, {255069, 100, true, C}});
        ok = say(k.client_ack, "client Ack one tick early is sent") && ok;
        PortableSupervisor n; session(n);
        const std::uint64_t click = 1000;
        n.stop_notice_at = click + 5000;
        dispatch(n, {{5999, 100, true, C}});
        ok = say(!n.stop_notice, "no Stop notice before click + 5 s") && ok;
        dispatch(n, {{6000, ClientFinal, false, C}, {6000, 100, true, C}});
        ok = say(n.stop_notice && n.client_final, "Stop notice at click + 5 s is nonterminal: the Final still arrives") && ok;
    }
    {   // First settlement trigger wins; the turn deadline itself is a trigger; saturation, no wrap.
        PortableSupervisor s; session(s);
        ok = say(s.server.settlement == 254000, "settlement = turn + 10 s before any trigger") && ok;
        s.server.settlement_trigger(20000); s.server.settlement_trigger(30000); s.server.settlement_trigger(19000);
        ok = say(s.server.settlement == 29000, "first applicable (earliest) trigger wins; later ones never extend") && ok;
        PortableSupervisor sat; sat.client.prompt_complete(TD::kNever - 5);
        sat.apply_deadline(PortableClockDomain::Client, TD::kNever - 1);
        ok = say(sat.client.delivery == TD::kNever && !sat.client_final_expired, "saturated client deadline never wraps") && ok;
    }
    return ok;
}

bool sec002_stop_wake_path() {
    bool ok = true;
    // Test-only notification spy (runbook 002): replaces the worker's stop notification, counts
    // exactly one observation, forwards notify_all on the worker's retirement condition variable
    // and so releases the supervisor's virtual wait. Policy Omit models a missing notification.
    struct Spy {
        PortableSupervisor* sup = nullptr;
        bool omit = false;
        static void notify(void* c, std::condition_variable& retirement_cv) noexcept {
            auto* spy = static_cast<Spy*>(c);
            if (spy->omit) return;
            try {
                { std::lock_guard<std::mutex> l(spy->sup->m); ++spy->sup->wake_observations; spy->sup->wake_observed = true; }
                spy->sup->cv.notify_all();
            } catch (...) {}
            retirement_cv.notify_all();
        }
    };
    auto run = [&](bool omit, const std::string& label) {
        PortableSupervisor sup; Spy spy; spy.sup = &sup; spy.omit = omit;
        Gate entry;
        auto engine = std::make_unique<Typed>(); engine->entry = &entry;
        WorkerTestObservers o; o.context = &spy; o.retirement_stop_notify = &Spy::notify;
        auto w = InferenceWorkerTestAccess::make(std::move(engine), o);
        sup.worker = w.get();
        entry.arm();
        W::SubmitOptions so; so.adaptive = true; so.intent = TaskIntent::QuickChat;
        const auto t = w->submit("held", so);
        sup.holding = true; sup.held_instance = t.instance; sup.held_ticket = t.id;
        ok = say(entry.wait_reached(), label + ": ticket held, not retired") && ok;
        sup.monitor = std::thread([&sup, t] {
            if (sup.worker->wait_retired(t, std::chrono::milliseconds(1))) {
                std::lock_guard<std::mutex> l(sup.m); sup.retired_seen = true; return;
            }
            // Not retired: park in the deterministic virtual wait. Only an observed stop wake (or
            // the test's explicit abort) releases it; the watchdog is a hang guard, never a pass.
            std::unique_lock<std::mutex> l(sup.m);
            sup.parked = true; sup.cv.notify_all();
            if (!sup.cv.wait_for(l, kBound, [&] { return sup.wake_observed || sup.abort; })) sup.watchdog = true;
        });
        {
            std::unique_lock<std::mutex> l(sup.m);
            ok = say(sup.cv.wait_for(l, kBound, [&] { return sup.parked; }), label + ": monitor parked before the stop") && ok;
        }
        bool parked_after_omitted = false;
        if (!omit) {
            sup.stop_monitor();   // request_stop -> the worker's notification call site -> the spy -> release
        } else {
            (void) w->request_stop(InferenceDispatchQueue::StopMode::DiscardPending);   // notification omitted
            {
                std::lock_guard<std::mutex> l(sup.m);
                parked_after_omitted = !sup.wake_observed && sup.wake_observations == 0;
                sup.abort = true;
            }
            sup.cv.notify_all();
            sup.stop_monitor();
        }
        const int observed = sup.wake_observations;
        const bool by_wake = sup.wake_observed && !sup.watchdog && !sup.retired_seen && !sup.abort;
        const bool joined = !sup.monitor.joinable() && sup.stopped;
        const bool still_held = !w->wait_retired(t, std::chrono::milliseconds(1)) &&
                                !sup.consume_retirement(t, false, w->wait_retired(t, std::chrono::milliseconds(1)), true, true) &&
                                !sup.may_submit();
        entry.open();
        w->stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
        return std::make_tuple(observed, by_wake, joined, still_held, parked_after_omitted);
    };
    {
        const auto [observed, by_wake, joined, still_held, unused] = run(false, "stop wake");
        (void) unused;
        ok = say(observed == 1, "exactly one observed stop wake") && ok;
        ok = say(by_wake, "monitor's virtual wait released by the observed notification") && ok;
        ok = say(joined, "controller-owned monitor joined (no detach)") && ok;
        ok = say(still_held, "positive retirement still required: ticket held, no next submission") && ok;
    }
    {
        // Control: an omitted notification is a named missing observation (no elapsed-time test).
        const auto [observed, by_wake, joined, still_held, parked_after_omitted] = run(true, "omitted-notification control");
        ok = say(parked_after_omitted, "control: after the stop request the monitor is still parked (missing wake observation)") && ok;
        ok = say(observed == 0 && !by_wake, "control: omitted notification yields no wake observation") && ok;
        ok = say(joined && still_held, "control: monitor joined, ticket still held") && ok;
    }
    return ok;
}

// Runbook 003: server and client deadlines live in separate clock domains with independent
// origins; a tick of one domain never expires, orders or quarantines anything of the other.
bool sec002_clock_domains_independent() {
    bool ok = true;
    using D = PortableClockDomain;
    {   // DOT inert witness, adapted only in its deadline call: an offset server clock far ahead.
        PortableSupervisor s;
        s.server = TD::at_connect(1000000); s.server.prompt_complete(1000100);
        s.client = TD::at_connect(10); s.client.prompt_complete(100);
        s.apply_deadline(D::Server, s.server.accepted);
        std::cout << "server-only expiry: accepted_expired=" << s.accepted_expired << " client_final_expired=" << s.client_final_expired << '\n';
        ok = say(s.accepted_expired && !s.client_final_expired, "server-only expiry: accepted_expired=1 client_final_expired=0") && ok;
        s.stop_notice_at = 5000;   // a Stop click at 0 on the client clock; no client Final yet
        s.apply_deadline(D::Server, s.server.accepted);
        ok = say(!s.stop_notice, "no server tick raises the client Stop notice") && ok;
        s.client_final = true; s.client.final_written(200);   // a valid client Final: Ack cap 5200 on the client clock
        s.apply_deadline(D::Server, TD::kNever - 1);
        ok = say(s.delivery_expired, "a late server tick expires server delivery") && ok;
        ok = say(!s.client_ack_expired && !s.stop_notice, "no server tick expires the client Ack cap or Stop notice") && ok;
    }
    {   // Reciprocal: an offset client clock far ahead of the server's.
        PortableSupervisor s;
        s.server = TD::at_connect(10); s.server.prompt_complete(100);
        s.client = TD::at_connect(1000000); s.client.prompt_complete(1000100);
        s.stop_notice_at = 1000000 + 5000;
        s.holding = true; s.held_instance = 7; s.held_ticket = 1;
        s.apply_deadline(D::Client, s.client.delivery);
        ok = say(s.client_final_expired && s.stop_notice, "client-only expiry: client Final deadline and Stop notice") && ok;
        ok = say(!s.accepted_expired && !s.delivery_expired && !s.receipt_expired && !s.quarantined,
                 "a client tick never expires a server deadline or quarantines") && ok;
        // The server domain still expires on its own clock, expiry-first at equality.
        s.apply_deadline(D::Server, s.server.accepted - 1);
        ok = say(!s.accepted_expired, "server domain: one tick before the Accepted deadline is open") && ok;
        s.apply_deadline(D::Server, s.server.accepted);
        ok = say(s.accepted_expired && !s.quarantined, "server domain: Accepted expires exactly at its own deadline") && ok;
        s.apply_deadline(D::Server, s.server.settlement);
        ok = say(s.quarantined && !s.may_submit(), "server domain: the settlement cutoff quarantines the held ticket") && ok;
        s.apply_deadline(D::Client, 0);
        ok = say(s.quarantined, "quarantine stays sticky") && ok;
    }
    return ok;
}

// Runbook 003: reuse needs a bound worker and that worker's positive same-ticket retirement.
bool sec002_unbound_worker_holds() {
    bool ok = true;
    const auto slice = std::chrono::milliseconds(20);
    {   // DOT inert witness: unbound supervisor holding (7, 1) with every caller flag true.
        PortableSupervisor unbound;
        unbound.holding = true; unbound.held_instance = 7; unbound.held_ticket = 1;
        W::Ticket t; t.instance = 7; t.id = 1;
        const bool denied = !unbound.consume_retirement(t, true, true, true, true) && !unbound.may_submit();
        std::cout << "unbound model denies reuse=" << denied << '\n';
        ok = say(denied && unbound.holding && unbound.consumed == 0, "unbound model denies reuse=1") && ok;
    }
    {   // A real retired ticket: unbound, then bound to another worker, then to its own worker.
        Rig r, other;
        const auto a = r.submit("a");
        ok = say(ready(a) && r.wait_retired(a.id) && r.w->wait_retired(a, slice), "A settled and positively retired") && ok;
        PortableSupervisor s;
        s.holding = true; s.held_instance = a.instance; s.held_ticket = a.id;
        ok = say(!s.consume_retirement(a, true, r.w->wait_retired(a, slice), true, true) && !s.may_submit(),
                 "real proof exists, but an unbound supervisor still holds") && ok;
        s.worker = other.w.get();
        ok = say(!s.consume_retirement(a, true, r.w->wait_retired(a, slice), true, true) && !s.may_submit(),
                 "bound to a worker that did not issue A: still held") && ok;
        s.worker = r.w.get();
        ok = say(s.consume_retirement(a, true, r.w->wait_retired(a, slice), true, true) && s.may_submit() && s.consumed == 1,
                 "bound issuing worker with positive same-ticket proof: reuse") && ok;
    }
    {   // Bound but not retired: a supplied true is not proof; a late proof never clears quarantine.
        Rig r; r.entry.arm();
        const auto h = r.submit("h");
        ok = say(r.entry.wait_reached(), "H held in the engine") && ok;
        PortableSupervisor s; s.worker = r.w.get();
        s.holding = true; s.held_instance = h.instance; s.held_ticket = h.id;
        ok = say(!s.consume_retirement(h, true, true, true, true) && !s.may_submit(), "bound but unretired: a supplied true is not proof") && ok;
        s.server = TD::at_connect(0); s.server.prompt_complete(1000); s.server.settlement_trigger(3000);
        s.apply_deadline(PortableClockDomain::Server, 13000);
        r.entry.release();
        ok = say(ready(h) && r.wait_retired(h.id), "H settles and retires late") && ok;
        ok = say(s.quarantined && !s.consume_retirement(h, true, r.w->wait_retired(h, slice), true, true) && !s.may_submit(),
                 "bound late proof cannot clear quarantine") && ok;
    }
    return ok;
}

using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };
std::vector<Case> cases() {
    return {
        {"qa001.typed_table", qa001_typed_table},
        {"qa001.normalised_shapes", qa001_normalised_shapes},
        {"qa001.fail_closed_origin", qa001_fail_closed_origin},
        {"qa001.atomic_cancel_pairs", qa001_atomic_cancel_pairs},
        {"qa001.staged_compat", qa001_staged_compat},
        {"qa001.worker_terminal_truth", qa001_worker_terminal_truth},
        {"qa001.ticket_origin_binding", qa001_ticket_origin_binding},
        {"qa001.worker_instance_binding", qa001_worker_instance_binding},
        {"arch002.accepted_lost", arch002_accepted_lost},
        {"arch002.refusal9_epoch", arch002_refusal9_epoch},
        {"arch002.ack_requires_end", arch002_ack_requires_end},
        {"arch002.trailing_preserves_final", arch002_trailing_preserves_final},
        {"arch002.crossing_ack_order", arch002_crossing_ack_order},
        {"arch002.fresh_epoch_no_replay", arch002_fresh_epoch_no_replay},
        {"arch002.mock_peer_grammar", arch002_mock_peer_grammar},
        {"arch002.refusal9_bytes", arch002_refusal9_bytes},
        {"arch002.receipt_end_consumer", arch002_receipt_end_consumer},
        {"arch002.crossing_transcript_consumer", arch002_crossing_transcript_consumer},
        {"arch002.order_gates_receipt", arch002_order_gates_receipt},
        {"sec002.future_not_retired", sec002_future_not_retired},
        {"sec002.retire_ticket_match", sec002_retire_ticket_match},
        {"sec002.seal_before_envelope", sec002_seal_before_envelope},
        {"sec002.tie_at_deadline", sec002_tie_at_deadline},
        {"sec002.cancel_click_clock", sec002_cancel_click_clock},
        {"sec002.quarantine_monitor_stop", sec002_quarantine_monitor_stop},
        {"sec002.proof_before_next_submit", sec002_proof_before_next_submit},
        {"sec002.deadline_dispatch", sec002_deadline_dispatch},
        {"sec002.stop_wake_path", sec002_stop_wake_path},
        {"sec002.clock_domains_independent", sec002_clock_domains_independent},
        {"sec002.unbound_worker_holds", sec002_unbound_worker_holds},
    };
}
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

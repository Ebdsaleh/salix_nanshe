#include <salix/nanshe.hpp>
#include "Turn.h"
#include <core/ConversationSessions.h>
#include <core/GenerationTurn.h>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace interop {
std::unique_ptr<core::ITypedEngine> makeEmbedded(
    Turn&, std::function<std::vector<core::ConversationHistory::Message>()>);
}

namespace salix::nanshe::v1 {
namespace core = ::nanshe::core;
namespace {
using Sessions = core::ConversationSessions;
using namespace interop;
Id tick() { return core::SteadyMonoClock{}.now_ms(); }
std::atomic<bool> occupied{false};
struct Runtime {
    Turn turn;
    std::shared_ptr<const int> owner = std::make_shared<int>(0);
    std::unique_ptr<Sessions> sessions = std::make_unique<Sessions>();
    Id current = 0, last = 0;
    std::unique_ptr<core::ITypedEngine> engine;
    ~Runtime() {
        engine.reset();
        turn.reservation.retire();
    }
    auto snapshot() const {
        std::vector<Sessions::Message> out;
        require(sessions->snapshot(current, out));
        return out;
    }
    bool healthy() {
        const auto sample = observe(tick());
        return !turn.ledger.update(turn.policy, sample, tick()) && turn.renew(sample)
               && turn.reservation.valid();
    }
};
bool configure(const Config& c, ModelPolicy& p) {
    if (c.path.empty() || c.path.size() > 32768 || c.path.find('\0') != std::string::npos ||
        !core::valid_utf8(c.path) || c.pci.size() > 16 || c.pci.find('\0') != std::string::npos ||
        (c.profile != Profile::Qwen4 && c.profile != Profile::Granite33)) return false;
    if (c.device == Device::CUDA) {
        p.cudaKey = pciKey(c.pci.c_str());
        if (!c.layers || !p.cudaKey) return false;
    } else if (c.device != Device::CPU || c.layers || !c.pci.empty()) return false;
    p.qwen = c.profile == Profile::Qwen4;
    p.threads = c.threads;
    p.gpuLayers = c.layers;
    p.vramMiB = c.vram_mib;
    p.ramMiB = c.ram_mib;
    p.context = c.context;
    p.loadMs = c.load_ms;
    p.poolMiB = c.pool_mib;
    p.poolVramMiB = c.pool_vram_mib;
    try { p.validateResident(true, false, true); } catch (...) { return false; }
    return true;
}
} // namespace

bool Request::begin() noexcept {
    State expected = Fresh;
    return state.compare_exchange_strong(expected, Active);
}
bool Request::cancel() noexcept {
    auto old = state.load();
    while (old == Fresh || old == Active) {
        if (state.compare_exchange_weak(old, Stopped)) {
            stop.store(true);
            return true;
        }
    }
    return false;
}
bool Request::seal() noexcept { return state.exchange(Done) == Active; }

struct Engine::Impl {
    std::mutex lock;
    std::condition_variable cv;
    bool quitting = false;
    std::atomic_flag active = ATOMIC_FLAG_INIT;
    std::unique_ptr<Runtime> live;
    Id loads = 0, unloads = 0;
    const char* retirement = "";
    std::thread monitor;

    // Reject recursive calls before touching the mutex held across inference.
    struct Guard {
        Impl& host;
        bool entered;
        explicit Guard(Impl& h) : host(h), entered(!h.active.test_and_set()) {
            if (entered) {
                host.lock.lock();
                // Enforce expiry even if the periodic sampler has not run yet.
                if (host.live && tick() - host.live->last >= 60000) host.retire("idle");
            }
        }
        ~Guard() {
            if (entered) {
                host.lock.unlock();
                host.active.clear();
            }
        }
    };
    void retire(const char* why) {
        if (!live) return;
        live.reset();
        ++unloads;
        retirement = why;
        occupied.store(false);
    }
    bool valid(const Session& s) const {
        return live && s.owner.lock() == live->owner && live->sessions->contains(s.id);
    }
    Impl() : monitor([this] {
        std::unique_lock<std::mutex> hold(lock);
        while (!cv.wait_for(hold, std::chrono::milliseconds(200), [this]{ return quitting; })) {
            if (!live) continue;
            try {
                if (tick() - live->last >= 60000) retire("idle");
                else if (!live->healthy()) retire("pressure");
            } catch (...) { retire("telemetry"); }
        }
    }) {}
    ~Impl() {
        {
            std::lock_guard<std::mutex> hold(lock);
            quitting = true;
        }
        cv.notify_all();
        monitor.join();
        retire("shutdown");
    }
};
Engine::Engine() : impl(std::make_unique<Impl>()) {}
Engine::~Engine() = default;

Result Engine::load(const Config& c, Request& request) {
    Impl::Guard g(*impl);
    if (!g.entered || impl->live) return {Status::Busy, "busy"};
    ModelPolicy policy;
    if (!configure(c, policy)) return {Status::Invalid, "configuration"};
    if (occupied.exchange(true)) return {Status::Busy, "model_slot"};
    if (!request.begin()) {
        occupied.store(false);
        return request.stop ? Result{Status::Cancelled, "cancelled"} : Result{Status::Used, "used"};
    }
    std::unique_ptr<Runtime> pending;
    const auto start = attempt([&] {
        pending = std::make_unique<Runtime>();
        auto& t = pending->turn;
        t.policy = policy;
        t.model = c.path;
        t.startup = {tick() + c.load_ms, [&request]{ return request.stop.load(); }};
        pending->engine = makeEmbedded(t, [r=pending.get()]{ return r->snapshot(); });
        t.startup.check();
        t.startup.cancelled = {};
        pending->last = tick();
    });
    const bool settled = request.seal();
    if (!settled || start != Start::Ready) {
        pending.reset();
        occupied.store(false);
        if (!settled || start == Start::Cancelled)
            return {Status::Cancelled, "cancelled"};
        return {Status::StartupFailed, reason(start)};
    }
    impl->live = std::move(pending);
    ++impl->loads;
    return {Status::Ok, "ready"};
}
Result Engine::unload() {
    Impl::Guard g(*impl);
    if (!g.entered) return {Status::Busy, "busy"};
    impl->retire("explicit");
    return {Status::Ok, "unloaded"};
}
Result Engine::open(Session& s) {
    Impl::Guard g(*impl);
    if (!g.entered) return {Status::Busy, "busy"};
    if (!impl->live) return {Status::NotLoaded, "not_loaded"};
    if (impl->valid(s)) return {Status::Invalid, "already_open"};
    auto id = impl->live->sessions->open();
    if (!id) return {Status::Capacity, "session_limit"};
    s.id = *id;
    s.owner = impl->live->owner;
    return {Status::Ok, "opened"};
}
Result Engine::close(const Session& s) {
    Impl::Guard g(*impl);
    if (!g.entered) return {Status::Busy, "busy"};
    if (!impl->valid(s)) return {Status::InvalidSession, "session"};
    impl->live->sessions->close(s.id);
    return {Status::Ok, "closed"};
}
Result Engine::history(const Session& s, std::vector<Message>& out) {
    Impl::Guard g(*impl);
    if (!g.entered) return {Status::Busy, "busy"};
    if (!impl->valid(s)) return {Status::InvalidSession, "session"};
    std::vector<Sessions::Message> snapshot;
    if (!impl->live->sessions->snapshot(s.id, snapshot)) return {Status::Failed, "snapshot"};
    std::vector<Message> copy;
    for (auto& m : snapshot)
        copy.push_back({m.role == core::ConversationHistory::Role::Assistant, std::move(m.text)});
    out.swap(copy);
    return {Status::Ok, "snapshot"};
}
Result Engine::diagnostics(Diagnostics& out) {
    Impl::Guard g(*impl);
    if (!g.entered) return {Status::Busy, "busy"};
    out = {};
    out.loads = impl->loads;
    out.unloads = impl->unloads;
    out.last_retirement = impl->retirement;
    if (impl->live) {
        const auto& t = impl->live->turn;
        out.loaded = true;
        out.model_bytes = t.ledger.buffers.model;
        out.device_bytes = t.ledger.buffers.device_total;
        out.pci_key = t.ledger.deviceKey;
        out.layers = t.policy.gpuLayers;
        out.context = t.ledger.context;
    }
    return {Status::Ok, "status"};
}

Reply Engine::send(const Session& s, std::string_view input, Request& request,
                   Preview preview, unsigned deadline, unsigned tokens) {
    Impl::Guard g(*impl);
    if (!g.entered) return Reply(Status::Busy, "busy");
    if (!impl->live) return Reply(Status::NotLoaded, "not_loaded");
    if (!impl->valid(s)) return Reply(Status::InvalidSession, "session");
    if (!deadline || deadline > 240000 || input.empty() || input.size() > maxPrompt ||
        !literal(std::string(input))) return Reply(Status::Invalid, "input");
    auto& runtime = *impl->live;
    auto policy = runtime.turn.policy;
    policy.tokens = tokens;
    try { policy.validate(false); } catch (...) { return Reply(Status::Invalid, "tokens"); }
    if (!request.begin())
        return request.stop ? Reply(Status::Cancelled, "cancelled") : Reply(Status::Used, "used");
    try {
        const auto id = s.id;
        const std::string prompt(input);
        auto next = std::make_unique<Sessions>(*runtime.sessions);
        if (!next->append_user(id, prompt)) {
            request.seal();
            return Reply(Status::Invalid, "history_input");
        }
        bool callback_failed = false;
        Preview stream = [&](std::string_view prefix) {
            if (!request.stop && preview) {
                try { preview(prefix); }
                catch (...) { callback_failed = true; request.cancel(); }
            }
        };
        core::TypedTurnOptions opts;
        opts.adaptive = true;
        opts.cancel = &request.stop;
        opts.preview = &stream;
        opts.max_total_tokens = tokens;
        opts.client_max_body_bytes = maxBody;
        opts.client_deadline_ms = tick() + deadline;
        runtime.current = id;
        auto r = runtime.engine->generate_turn(prompt, opts);
        runtime.last = tick();
        Reply reply(Status::Failed, core::stop_reason_name(r.stop));
        reply.load = impl->loads;
        reply.backend = core::backend_kind_name(r.backend);
        reply.text = std::move(r.body);
        reply.prompt = r.counters.prompt_tokens;
        reply.evaluated = r.counters.evaluated_input;
        reply.sampled = r.counters.sampled;
        reply.accepted = r.counters.accepted;
        reply.omitted_pairs = r.context_pairs_omitted;
        reply.prefill_ms = r.timings.prefill_ms;
        reply.decode_ms = r.timings.decode_ms;
        reply.total_ms = r.timings.total_ms;
        using Outcome = core::TurnOutcome;
        const bool healthy = runtime.healthy();
        if (!healthy) {
            reply.reason = "pressure";
            impl->retire("pressure");
        } else if (r.outcome == Outcome::Completed) {
            const auto expected = policy.cudaKey ? core::BackendKind::VerifiedCuda : core::BackendKind::Cpu;
            if (r.backend != expected) {
                reply.reason = "placement";
                impl->retire("placement");
            } else {
                reply.verified_gpu_layers = policy.gpuLayers;
                const auto replay = core::replay_projection(reply.text, false, 1024, reply.excerpted);
                if (!replay.empty() && literal(replay) && next->append_assistant(id, replay))
                    reply.status = Status::Ok;
                else reply.reason = "history_output";
            }
        } else if (r.outcome == Outcome::Cancelled) reply.status = Status::Cancelled;
        else if (r.outcome == Outcome::Partial) reply.status = Status::Partial;
        else if (r.outcome == Outcome::Refused) reply.status = Status::Refused;

        // No callback or fallible operation between winning settlement and commit.
        if (!request.seal()) {
            reply.status = callback_failed ? Status::CallbackFailed : Status::Cancelled;
            reply.reason = callback_failed ? "callback" : "cancelled";
            reply.excerpted = false;
        } else if (reply) {
            runtime.sessions.swap(next);
            reply.committed = true;
        }
        return reply;
    } catch (...) {
        const bool completed = request.seal();
        impl->retire("exception");
        return completed ? Reply(Status::Failed, "engine") : Reply(Status::Cancelled, "cancelled");
    }
}
} // namespace salix::nanshe::v1

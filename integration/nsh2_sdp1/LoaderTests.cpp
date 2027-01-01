#include "Resources.h"
#include <core/GenerationTurn.h>
#include <engine/llama/GraniteConversationEngine.h>
#include <iostream>
using namespace nanshe::engine::llama;
using namespace interop;
using namespace nanshe::core;

namespace {
struct Veto final : LoadObserver {
    LoadPoint point;
    bool veto, hit = false;
    Veto(LoadPoint p, bool fail) : point(p), veto(fail) {}
    bool proceed(LoadPoint p, Id, Id) noexcept override {
        if (p == point)
            hit = true;
        return !(hit && veto);
    }
};
} // namespace
int main(int argc, char **argv) {
    require(argc == 2);
    GraniteConversationEngine engine;
    require(engine.set_thread_count(1));
    // Inject failure only through the caller-owned pressure callback. No
    // product test switches. The exception stays in C++ outside llama kernels.
    {
        GraniteConversationEngine session;
        require(session.set_thread_count(1));
        Veto ok(LoadPoint::Ready, false);
        require(session.load_supervised(argv[1], ok));
        const auto before = session.usage();
        require(before.breakdown && before.context > 0 && before.model && before.compute && !before.device);
        for (unsigned when : {1u, 2u, 4u}) {
            TypedTurnOptions opts;
            unsigned checks = 0;
            std::function<bool()> pressure = [&] { return ++checks == when; };
            opts.pressure = &pressure;
            auto r = session.generate_stage("test", "hello", opts);
            require(r.stop == StopReason::ResourcePressure && !r.history_committed && checks == when);
            require((when == 4 && r.outcome == TurnOutcome::Partial && r.body == "Z") ||
                    (when < 4 && r.outcome == TurnOutcome::Failed && r.body.empty()));
            std::cout << "PASS governor revoked at boundary " << when
                      << " with accepted=" << r.counters.accepted << "\n";
        }
        // Exercise the real Linux working set while llama.cpp owns a live
        // context. Bound the extra pages to 16 MiB, withdraw after the first
        // accepted token, then recover in the same model without replay.
        {
            const auto steady = SteadyMonoClock{};
            const auto initial = observe(steady.now_ms());
            require(initial.rss && *initial.rss);
            ModelPolicy p;
            p.rssMiB = static_cast<unsigned>((*initial.rss >> 20) + 5);
            Ledger measured;
            require(!measured.update(p, initial, steady.now_ms()));
            std::vector<unsigned char> pages;
            unsigned samples = 0;
            std::function<bool()> live = [&] {
                if (++samples != 4)
                    return false;
                pages.resize(16u << 20, 0x55);
                const auto used = observe(steady.now_ms());
                return measured.update(p, used, steady.now_ms());
            };
            TypedTurnOptions request;
            request.pressure = &live;
            const auto r = session.generate_stage("test", "hello", request);
            require(measured.limit == Limit::Rss && r.stop == StopReason::ResourcePressure &&
                    r.outcome == TurnOutcome::Partial && r.counters.accepted == 1 && !r.history_committed &&
                    measured.peak && *measured.peak > (Id{p.rssMiB} << 20));
            std::cout << "PASS live RSS withdrawal after one token initial=" << *initial.rss
                      << " cap=" << (Id{p.rssMiB} << 20) << " peak=" << *measured.peak << "\n";
        }
        require(session.generate_stage("test", "hello", {}).outcome == TurnOutcome::Completed);
        TypedTurnOptions opts;
        Ledger lease;
        unsigned calls = 0;
        std::function<bool()> fault = [&]() -> bool {
            if (++calls == 2)
                throw std::bad_alloc{};
            return false;
        };
        opts.pressure = &fault;
        auto r = lease.protect(opts.intent, [&] { return session.generate_stage("test", "hello", opts); });
        require(lease.limit == Limit::Allocation && r.outcome == TurnOutcome::Failed &&
                r.stop == StopReason::ResourcePressure && r.body.empty() && result_invariants_hold(r));
        std::atomic<bool> cancel{true};
        opts.pressure = nullptr;
        opts.cancel = &cancel;
        auto cancelled = session.generate_stage("test", "hello", opts);
        require(cancelled.outcome == TurnOutcome::Cancelled && !cancelled.history_committed);
        cancel = false;
        auto next = session.generate_stage("test", "hello", opts);
        require(next.outcome == TurnOutcome::Completed && next.body == "Z");
        auto usage = session.usage();
        require(usage.kv_positions > 0 && usage.kv_positions <= usage.context_tokens &&
                usage.context == before.context);
        session.unload_model_asset();
        require(!session.usage().breakdown && !session.residency().loaded);
        std::cout
            << "PASS injected allocation interruption, cancellation, KV cleanup and usable next request\n";
    }
    unsigned serial = 0;
    for (auto point : {LoadPoint::Backend, LoadPoint::Weights, LoadPoint::Tensor, LoadPoint::Vocabulary,
                       LoadPoint::Context, LoadPoint::Ready}) {
        Veto veto(point, true);
        const auto before = engine.residency();
        require(!engine.load_supervised(argv[1], veto));
        auto after = engine.residency();
        require(veto.hit && !after.loaded && !after.model && after.load_serial == serial);
        if (point >= LoadPoint::Vocabulary)
            require(after.unload_count == before.unload_count + 1);
        engine.unload_model_asset();
        require(engine.residency().unload_count == after.unload_count);
        Veto ok(LoadPoint::Ready, false);
        require(engine.load_supervised(argv[1], ok) && ok.hit);
        auto r = engine.residency();
        require(r.loaded && r.model && r.load_serial == ++serial);
        TypedTurnOptions opts;
        std::function<bool()> pressure = [] { return true; };
        opts.pressure = &pressure;
        auto failed = engine.generate_stage("test", "hello", opts);
        require(failed.stop == StopReason::ResourcePressure && !failed.history_committed);
        opts.pressure = nullptr;
        auto answer = engine.generate_stage("test", "hello", opts);
        require(answer.outcome == TurnOutcome::Completed && answer.body == "Z" && !answer.history_committed);
        engine.unload_model_asset();
        require(!engine.residency().loaded && engine.residency().unload_count == after.unload_count + 1);
        std::cout << "PASS actual loader veto point " << static_cast<int>(point)
                  << ", retry, pressure, CPU decode, release\n";
    }
}

#include "Startup.h"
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

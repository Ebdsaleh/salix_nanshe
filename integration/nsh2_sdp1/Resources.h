#pragma once
#include "Startup.h"
#include <engine/llama/Llama_Engine.h>
#include <optional>

namespace interop {
using Buffers = nanshe::engine::llama::ModelUsage;
using Count = std::optional<Id>;

struct HostUse {
    core::CapSample host;
    Count rss, peak, commitFree, cgroupCurrent, cgroupHigh;
};
HostUse observe(Id now);
std::string admissionBaseline(const ModelPolicy &, const HostUse &);
enum class Limit { None, Unknown, Host, Commit, Cgroup, Rss, Device, Allocation, Buffers };
const char *label(Limit) noexcept;

// One owner at a time. Startup thread -> inference worker -> joined launcher.
// Reports are observational and never authorize a turn or an acknowledgement.
struct Ledger {
    Limit limit = Limit::None;
    Count initial, loaded, finalRss, peak, minimum, threadsAvailable, commitFree, cgroupHigh, cgroupCurrent;
    Count deviceEstimate, vramBefore, vramLow, vramTotal;
    // Zero is unknown. CUDA ordinals alone are process-local and may be remapped.
    std::uint32_t deviceKey = 0;
    Footprint cost{};
    Buffers buffers{};
    unsigned requested = 0, context = 0, threads = 0, tokens = 0, samples = 0, positions = 0;
    Id next = 0;
    bool reduced = false, warning = false, report = false;
    bool blocked(Limit why) noexcept;
    bool update(const ModelPolicy &, const HostUse &, Id now);
    void choose(const ModelPolicy &, const HostUse &, const Footprint &, Id now);
    void prepare(const ModelPolicy &, const Footprint &, const Startup &,
                 HostUse (*sample)(Id) = observe);
    Id projectedDevice(const ModelPolicy &) const;
    bool deviceRoom(const ModelPolicy &, Id available, Id total, bool allocating);
    bool account(const ModelPolicy &, const Buffers &);
    unsigned tokenLimit(unsigned ceiling) const noexcept;
    template <class F> core::GenerationResult protect(core::TaskIntent intent, F &&run) {
        try {
            return run();
        } catch (const std::bad_alloc &) {
            blocked(Limit::Allocation);
            core::GenerationResult r;
            r.intent = intent;
            r.stop = core::StopReason::ResourcePressure;
            r.outcome = core::TurnOutcome::Failed;
            return r;
        }
    }
    std::string json(const ModelPolicy &) const;
};
} // namespace interop

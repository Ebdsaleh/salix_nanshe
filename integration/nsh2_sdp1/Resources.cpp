#include "Resources.h"
#include <core/GenerationTurn.h>
#include <algorithm>
#include <thread>
#include <chrono>
#include <charconv>
#include <cstdio>
#include <sstream>
#include <locale>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace interop {
namespace {
constexpr Id mib = Id{1} << 20;
void low(Count &v, Count n) {
    if (n && (!v || *v > *n))
        v = n;
}
void high(Count &v, Count n) {
    if (n && (!v || *v < *n))
        v = n;
}
#ifdef __linux__
Count counter(const char *path) {
    auto f = std::fopen(path, "r");
    if (!f)
        return {};
    char b[40] = {};
    const bool read = std::fgets(b, sizeof b, f) != nullptr;
    std::fclose(f);
    if (!read)
        return {};
    Id value{};
    auto end = b + std::char_traits<char>::length(b);
    if (end > b && end[-1] == '\n')
        --end;
    const auto result = std::from_chars(b, end, value);
    if (result.ec != std::errc{} || result.ptr != end)
        return {};
    return value;
}
#endif
} // namespace
HostUse observe(Id now) {
    HostUse u;
    u.host = capacity(now);
#if defined(__linux__)
    // VmHWM belongs to this process image. A forked launcher's pre-exec
    // high water mark can contaminate getrusage(RUSAGE_SELF).
    if (auto f = std::fopen("/proc/self/status", "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            unsigned long long kb = 0;
            if (std::sscanf(line, "VmRSS: %llu kB", &kb) == 1 && kb && kb <= UINT64_MAX / 1024)
                u.rss = Id(kb) * 1024;
            if (std::sscanf(line, "VmHWM: %llu kB", &kb) == 1 && kb && kb <= UINT64_MAX / 1024)
                u.peak = Id(kb) * 1024;
        }
        std::fclose(f);
    }
    u.cgroupHigh = counter("/sys/fs/cgroup/memory.high");
    u.cgroupCurrent = counter("/sys/fs/cgroup/memory.current");
#elif defined(_WIN32)
    PROCESS_MEMORY_COUNTERS m{};
    m.cb = sizeof m;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m)) {
        u.rss = m.WorkingSetSize;
        u.peak = m.PeakWorkingSetSize;
    }
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof status;
    if (GlobalMemoryStatusEx(&status))
        u.commitFree = status.ullAvailPageFile;
#endif
    return u;
}
const char *label(Limit why) noexcept {
    switch (why) {
    case Limit::None:
        return "none";
    case Limit::Unknown:
        return "missing_sample";
    case Limit::Host:
        return "host_reserve";
    case Limit::Commit:
        return "commit_reserve";
    case Limit::Cgroup:
        return "cgroup_high";
    case Limit::Rss:
        return "rss_ceiling";
    case Limit::Device:
        return "device_reserve";
    case Limit::Allocation:
        return "allocation";
    case Limit::Buffers:
        return "buffer_budget";
    }
    return "unknown";
}
bool Ledger::blocked(Limit why) noexcept {
    if (limit == Limit::None)
        limit = why;
    return true;
}
bool Ledger::update(const ModelPolicy &p, const HostUse &u, Id now) {
    if (limit != Limit::None)
        return true;
    if (!samples)
        initial = u.rss;
    ++samples;
    next = now > UINT64_MAX - 50 ? UINT64_MAX : now + 50;
    high(peak, u.peak);
    high(peak, u.rss);
    low(minimum, u.host.ram_available);
    low(threadsAvailable, u.host.cpu_threads);
    low(commitFree, u.commitFree);
    high(cgroupCurrent, u.cgroupCurrent);
    low(cgroupHigh, u.cgroupHigh);
    const auto policy = resources(p);
    if (!u.host.ram_available || !core::sample_fresh(u.host, policy, now) || (p.rssMiB && !u.rss) ||
        (u.cgroupHigh && !u.cgroupCurrent))
        return blocked(Limit::Unknown);
    if (p.rssMiB && *u.rss > Id(p.rssMiB) * mib)
        return blocked(Limit::Rss);
    const auto reserve = core::ram_reserve(u.host, policy);
    if (*u.host.ram_available <= reserve)
        return blocked(Limit::Host);
    Id room = *u.host.ram_available - reserve;
    if (u.commitFree) {
        if (*u.commitFree <= policy.reserve_ram_floor)
            return blocked(Limit::Commit);
        room = std::min(room, *u.commitFree - policy.reserve_ram_floor);
    }
    if (u.cgroupHigh) {
        if (*u.cgroupCurrent >= *u.cgroupHigh)
            return blocked(Limit::Cgroup);
        room = std::min(room, *u.cgroupHigh - *u.cgroupCurrent);
    }
    if (p.rssMiB)
        room = std::min(room, Id(p.rssMiB) * mib - *u.rss);
    warning = warning || room < 128 * mib;
    return false;
}
std::string admissionBaseline(const ModelPolicy &p, const HostUse &u) {
    const auto value = [](Count n) { return n ? std::to_string(*n) : "unknown"; };
    const auto policy = resources(p);
    return "ram_total=" + value(u.host.ram_total) + " available=" + value(u.host.ram_available) +
           " reserve=" + std::to_string(core::ram_reserve(u.host,policy)) +
           " commit_free=" + value(u.commitFree) + " commit_floor=" + std::to_string(policy.reserve_ram_floor) +
           " rss=" + value(u.rss) + " pool_mib=" + std::to_string(p.poolMiB);
}

// Only before allocation. Re-sample transient OS pressure inside the original
// deadline. Never retry missing telemetry, hard budgets or an RSS ceiling.
void Ledger::prepare(const ModelPolicy &p, const Footprint &f, const Startup &startup,
                     HostUse (*sample)(Id)) {
    const core::SteadyMonoClock clock;
    for (unsigned retry=0;;++retry) {
        startup.check();
        const auto u=sample(clock.now_ms());
        startup.check();
        Ledger trial=*this;
        try {
            trial.choose(p,u,f,clock.now_ms());
            *this=trial;
            return;
        } catch (const StartupError &error) {
            const auto t=clock.now_ms();
            if (error.code!=Start::Pressure || (trial.limit!=Limit::Host && trial.limit!=Limit::Commit &&
                trial.limit!=Limit::Cgroup) || retry>=5 || t>=startup.deadline || startup.deadline-t<=50) {
                *this=trial;
                throw;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

void Ledger::choose(const ModelPolicy &p, const HostUse &u, const Footprint &f, Id now) {
    p.validate(false);
    cost = f;
    requested = p.context;
    // Even the minimum padded KV block cannot fit. This refusal is
    // independent of transient host pressure and never admits allocation.
    if (p.ramMiB && f.kv && f.kv % 2048 == 0 && f.training >= 64) {
        auto minimumCost=f;
        minimumCost.kv/=8;
        if (minimumCost.reservation()>Id(p.ramMiB)*mib) {
            blocked(Limit::Buffers);
            throw StartupError{Start::Reservation};
        }
    }
    if (update(p, u, now))
        throw StartupError{limit == Limit::Unknown ? Start::Telemetry : Start::Pressure};
    auto room = *u.host.ram_available - core::ram_reserve(u.host, resources(p));
    if (u.cgroupHigh)
        room = std::min(room, *u.cgroupHigh - *u.cgroupCurrent);
    if (u.commitFree)
        room = std::min(room, *u.commitFree - resources(p).reserve_ram_floor);
    const Id allowed = p.ramMiB ? std::min(room, mib * p.ramMiB) : room;
    // GGUF accounting is for a 2048-position F16 cache. Use complete
    // 256-position blocks only, including cache padding for short contexts.
    demand(f.kv && !(f.kv % 2048) && f.training >= 64, Start::Metadata);
    context = std::min(p.context, std::max(256u, f.training / 256 * 256));
    demand(f.kv / 2048 <= UINT64_MAX / context, Start::Reservation);
    const auto fits = [&] {
        cost.kv = (f.kv / 2048) * context;
        return cost.reservation() <= allowed;
    };
    while (!fits() && context > 256)
        context -= 256;
    if (!fits()) {
        blocked(Limit::Buffers);
        throw StartupError{Start::Reservation};
    }
    if (room - cost.reservation() < 128 * mib)
        warning = true;
    if (warning && context > 1024) {
        context = 1024;
        cost.kv = (f.kv / 2048) * context;
    }
    reduced = context < requested;
    auto decision = reserve(p, cost, u.host, now);
    threads = decision.threads;
    tokens = tokenLimit(p.tokens);
}
Id Ledger::projectedDevice(const ModelPolicy &p) const {
    require(cost.layers && p.gpuLayers);
    // Proportional layer estimate only. Check actual device buffers again at publication.
    const auto layers = std::min(p.gpuLayers, cost.layers);
    const auto bytes = cost.reservation() - Footprint::scratch;
    return bytes / cost.layers * layers +
           (bytes % cost.layers * Id(layers) + cost.layers - 1) / cost.layers + Footprint::scratch;
}

bool Ledger::deviceRoom(const ModelPolicy &p, Id available, Id total, bool allocating) {
    if (limit != Limit::None)
        return false;
    if (!total || available > total || !p.gpuLayers || !cost.layers) {
        blocked(Limit::Device);
        return false;
    }
    if (allocating)
        vramBefore = available;
    low(vramLow, available);
    vramTotal = total;
    core::CapSample device;
    device.vram_total = total;
    const auto keep = core::gpu_reserve(device, resources(p));
    if (available <= keep) {
        blocked(Limit::Device);
        return false;
    }
    if (allocating) {
        const auto projected = projectedDevice(p);
        deviceEstimate = projected;
        if (projected > available - keep || (p.vramMiB && projected > p.vramMiB * mib)) {
            blocked(Limit::Device);
            return false;
        }
    }
    return true;
}
bool Ledger::account(const ModelPolicy &p, const Buffers &b) {
    if (limit != Limit::None)
        return true;
    buffers = b;
    positions = std::max(positions, b.kv_positions);
    if (!b.breakdown || !b.model || !b.tensor_bytes || b.context_tokens != context ||
        b.kv_positions > context || !b.batch_tokens)
        return blocked(Limit::Unknown);
    if (p.gpuLayers) {
        if (!b.device || !b.device_model || !deviceRoom(p, b.free_vram, b.total_vram, false) ||
            (p.vramMiB && b.device_total > Id(p.vramMiB) * mib))
            return blocked(Limit::Device);
    } else if (b.device || b.device_total)
        return blocked(Limit::Device);
    if (p.ramMiB) {
        Id left = Id(p.ramMiB) * mib;
        for (auto bytes : {b.model, b.context, b.compute}) {
            if (bytes > left)
                return blocked(Limit::Buffers);
            left -= bytes;
        }
    }
    return false;
}
unsigned Ledger::tokenLimit(unsigned ceiling) const noexcept {
    return warning ? std::min(ceiling ? ceiling : 64u, 64u) : ceiling;
}
std::string Ledger::json(const ModelPolicy &p) const {
    // All labels are constants. Never include filesystem, prompt, URL or token data.
    std::ostringstream o;
    o.imbue(std::locale::classic());
    auto field = [&](const char *key, Count n) {
        o << ",\"" << key << "\":";
        if (n)
            o << *n;
        else
            o << "null";
    };
    auto known = [](Id n) -> Count { return n ? Count{n} : std::nullopt; };
    o << "{\"contract\":\"nanshe.resources/1\",\"requested\":\"" << (p.gpuLayers ? "cuda" : "cpu")
      << "\",\"placement\":\""
      << (!buffers.breakdown || (p.gpuLayers && !buffers.device_model) ? "unavailable"
          : buffers.device_model                                       ? "cuda_buffers"
                                                                       : "cpu_buffers")
      << "\",\"limit\":\"" << label(limit) << "\",\"warning\":" << (warning ? "true" : "false")
      << ",\"context_reduced\":" << (reduced ? "true" : "false");
    field("samples", samples);
    field("cpu_threads_available_min", threadsAvailable);
    field("threads_selected", known(threads));
    field("rss_initial_bytes", initial);
    field("rss_loaded_bytes", loaded);
    field("rss_after_release_bytes", finalRss);
    field("rss_peak_bytes", peak);
    field("ram_available_min_bytes", minimum);
    field("commit_free_min_bytes", commitFree);
    field("cgroup_high_bytes", cgroupHigh);
    field("cgroup_peak_sample_bytes", cgroupCurrent);
    field("file_bytes", known(cost.bytes));
    field("kv_estimate_bytes", known(cost.kv));
    field("scratch_estimate_bytes", cost.bytes ? Count{Footprint::scratch} : std::nullopt);
    field("context_requested", p.context);
    field("context_selected", known(context));
    field("token_ceiling", known(tokens));
    field("tensor_bytes", known(buffers.tensor_bytes));
    field("batch_tokens", known(buffers.batch_tokens));
    if (buffers.breakdown) {
        field("model_buffer_bytes", buffers.model);
        field("context_buffer_bytes", buffers.context);
        field("compute_buffer_bytes", buffers.compute);
        field("kv_positions_peak", positions);
        field("kv_used_estimate_bytes", context ? Count{cost.kv / context * positions} : std::nullopt);
    } else
        for (auto key : {"model_buffer_bytes", "context_buffer_bytes", "compute_buffer_bytes",
                         "kv_positions_peak", "kv_used_estimate_bytes"})
            field(key, {});
    field("gpu_layers_requested", p.gpuLayers);
    field("device_buffer_bytes", buffers.device ? Count{buffers.device_total} : std::nullopt);
    field("device_model_bytes", buffers.device ? Count{buffers.device_model} : std::nullopt);
    field("vram_estimate_bytes", deviceEstimate);
    field("vram_free_before_bytes", vramBefore);
    field("vram_free_min_bytes", vramLow);
    field("vram_total_bytes", vramTotal);
    o << "}";
    auto s = o.str();
    require(s.size() <= 2048);
    return s;
}
} // namespace interop

#include <core/ResourceGovernor.h>
#include <algorithm>
#include <sstream>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sched.h>
#include <cstdio>
#include <cstring>
#endif

namespace nanshe::core {
namespace {
std::uint64_t sat_sub(std::uint64_t a, std::uint64_t b) noexcept { return a > b ? a - b : 0; }
std::uint64_t sat_add(std::uint64_t a, std::uint64_t b) noexcept { return a > UINT64_MAX - b ? UINT64_MAX : a + b; }
std::uint64_t percent_ceil(std::uint64_t total, std::uint32_t pct) noexcept {
    if (pct == 0 || total == 0) return 0;
    const std::uint64_t whole = total / 100 * pct;
    const std::uint64_t rem = (total % 100) * pct;
    return whole + (rem + 99) / 100;
}
} // namespace

std::uint32_t target_threads(const CapSample& s, const ResourcePolicy& p) noexcept {
    if (p.thread_ceiling == 0) return 0;
    if (!s.cpu_threads || *s.cpu_threads == 0) return 1;           // unknown: one thread
    const std::uint32_t half = (*s.cpu_threads + 1) / 2;
    return std::max<std::uint32_t>(1, std::min({4u, half, p.thread_ceiling}));
}
std::uint64_t ram_reserve(const CapSample& s, const ResourcePolicy& p) noexcept {
    const std::uint64_t pct = s.ram_total ? percent_ceil(*s.ram_total, p.reserve_ram_percent) : 0;
    return std::max(p.reserve_ram_floor, pct);
}
std::uint64_t gpu_reserve(const CapSample& s, const ResourcePolicy& p) noexcept {
    const std::uint64_t pct = s.vram_total ? percent_ceil(*s.vram_total, p.reserve_gpu_percent) : 0;
    return std::max(p.reserve_gpu_floor, pct);
}
bool sample_fresh(const CapSample& s, const ResourcePolicy& p, std::uint64_t now_ms) noexcept {
    return now_ms >= s.sampled_at_ms && now_ms - s.sampled_at_ms <= p.sample_max_age_ms;
}
std::optional<std::uint64_t> ram_room(const CapSample& s, const ResourcePolicy& p, std::uint64_t reservations,
                                      std::uint64_t pending, std::uint64_t now_ms) noexcept {
    if (!s.ram_available || !sample_fresh(s, p, now_ms)) return std::nullopt;
    std::uint64_t room = sat_sub(*s.ram_available, sat_add(ram_reserve(s, p), pending));
    if (p.max_ram_commit != 0) room = std::min(room, sat_sub(p.max_ram_commit, reservations));
    return room;
}
std::uint64_t estimate_kv_bytes(std::uint32_t layers, std::uint32_t context, std::uint32_t kv_width_k,
                                std::uint32_t kv_width_v, std::uint32_t bytes_per_element) noexcept {
    const long double v = static_cast<long double>(layers) * context *
                          (static_cast<long double>(kv_width_k) + kv_width_v) * bytes_per_element;
    return v >= static_cast<long double>(UINT64_MAX) ? UINT64_MAX : static_cast<std::uint64_t>(v);
}

LoadAdmission admit_model_load(const CapSample& s, const ResourcePolicy& p, const ModelFootprint& f,
                               std::uint64_t now_ms) noexcept {
    LoadAdmission a;
    a.threads = target_threads(s, p);
    if (a.threads == 0) { a.diagnostic = DiagnosticCode::ResourceUnknown; a.reason = "thread ceiling 0 disables admission"; return a; }
    const auto room = ram_room(s, p, 0, 0, now_ms);
    a.memory_known = room.has_value();
    const std::uint64_t need = sat_add(sat_add(f.kv_bytes, f.scratch_bytes), f.weights_memory_mapped ? 0 : f.file_bytes);
    std::ostringstream why;
    if (!room) {
        if (p.require_known_memory) { a.diagnostic = DiagnosticCode::ResourceUnknown; a.reason = "RAM telemetry unknown or stale"; return a; }
        a.warning = true;
        why << "RAM telemetry unknown or stale: no headroom claimed; ";
    } else if (need > *room) {
        a.diagnostic = DiagnosticCode::ModelDoesNotFit;
        why << "estimated KV+scratch" << (f.weights_memory_mapped ? "" : "+weights") << " " << (need >> 20)
            << " MiB exceeds permitted RAM room " << (*room >> 20) << " MiB (reserve " << (ram_reserve(s, p) >> 20) << " MiB)";
        a.reason = why.str();
        return a;
    } else if (f.weights_memory_mapped && f.file_bytes > *room - need) {
        a.warning = true;
        why << "weights " << (f.file_bytes >> 20) << " MiB are memory-mapped and exceed the remaining room "
            << ((*room - need) >> 20) << " MiB: demand paging may be slow; ";
    }
    // GPU: never above the approved ceiling; never an automatic upgrade.
    a.gpu_layers = 0;
    if (p.approved_gpu_layers > 0) {
        const bool vram_known = s.vram_free.has_value() && sample_fresh(s, p, now_ms);
        if (vram_known && *s.vram_free <= gpu_reserve(s, p)) {
            if (p.allow_cpu_fallback) {
                a.warning = true;
                why << "GPU headroom below reserve: CPU only (fallback permitted); ";
            } else {
                a.diagnostic = DiagnosticCode::ModelDoesNotFit;
                why << "GPU free " << (*s.vram_free >> 20) << " MiB is below the reserve " << (gpu_reserve(s, p) >> 20)
                    << " MiB and CPU fallback is not permitted";
                a.reason = why.str();
                return a;
            }
        } else {
            a.gpu_layers = p.approved_gpu_layers;   // ceiling, not evidence of offload
            if (!vram_known) why << "GPU memory unknown before load: approved layers requested as-is (not raised); ";
        }
    }
    a.admit = true;
    a.reason = why.str();
    return a;
}

bool memory_pressure(const CapSample& s, const ResourcePolicy& p, std::uint64_t now_ms) noexcept {
    return s.ram_available && sample_fresh(s, p, now_ms) && *s.ram_available < ram_reserve(s, p);
}

std::string describe_admission(const LoadAdmission& a) {
    std::ostringstream o;
    o << "governor admit=" << (a.admit ? "yes" : "no") << " threads=" << a.threads << " gpu_layers=" << a.gpu_layers
      << " memory_known=" << (a.memory_known ? "yes" : "no");
    if (a.diagnostic != DiagnosticCode::None) o << " diagnostic=" << diagnostic_name(a.diagnostic);
    if (!a.reason.empty()) o << " note=\"" << a.reason << "\"";
    return o.str();
}

CapSample sample_host(std::uint64_t now_ms) {
    CapSample s;
    s.sampled_at_ms = now_ms;
#if defined(_WIN32)
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    if (GlobalMemoryStatusEx(&m)) { s.ram_total = m.ullTotalPhys; s.ram_available = m.ullAvailPhys; }
    DWORD_PTR proc = 0, sys = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys)) {
        std::uint32_t n = 0;
        for (DWORD_PTR v = proc; v; v &= v - 1) ++n;
        if (n) s.cpu_threads = n;
    }
    s.source = "windows-globalmemorystatusex";
#elif defined(__linux__)
    if (FILE* f = std::fopen("/proc/meminfo", "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            unsigned long long kb = 0;
            if (std::sscanf(line, "MemTotal: %llu kB", &kb) == 1) s.ram_total = static_cast<std::uint64_t>(kb) * 1024;
            else if (std::sscanf(line, "MemAvailable: %llu kB", &kb) == 1) s.ram_available = static_cast<std::uint64_t>(kb) * 1024;
        }
        std::fclose(f);
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) == 0) {
        const int n = CPU_COUNT(&set);
        if (n > 0) s.cpu_threads = static_cast<std::uint32_t>(n);
    }
    s.source = "linux-proc-meminfo";
#else
    s.source = "unknown-platform";
#endif
    return s;
}

} // namespace nanshe::core

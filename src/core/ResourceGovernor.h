#ifndef SALIX_NANSHE_RESOURCE_GOVERNOR_H
#define SALIX_NANSHE_RESOURCE_GOVERNOR_H
// Adaptive checkpoint 04: capacity is not permission (DOT _002 "Resource policy").
// Observed capability (CapSample, unknown != zero) is kept separate from what the operator
// permits (ResourcePolicy). The governor only ever LOWERS what an approved profile may use:
// it never raises GPU layers above the approved value, never switches backend silently and
// never treats unknown/stale telemetry as headroom. All numbers are DOT candidate starting
// values, not measured device behaviour. Portable; the host sampler is a thin OS adapter.
#include <core/GenerationOutcome.h>
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>

namespace nanshe::core {

struct CapSample {
    std::optional<std::uint64_t> ram_total, ram_available;   // bytes
    std::optional<std::uint64_t> vram_total, vram_free;      // bytes, selected device
    std::optional<std::uint32_t> cpu_threads;                // effective (affinity) threads
    std::uint64_t sampled_at_ms = 0;                         // IMonoClock
    std::uint64_t epoch = 0;                                 // model/device epoch
    std::string source;                                      // e.g. "linux-proc-meminfo"
};

struct ResourcePolicy {
    std::uint64_t max_ram_commit = 0;          // explicit ceiling for this process; 0 = none configured
    std::uint64_t reserve_ram_floor = 256ull << 20;
    std::uint32_t reserve_ram_percent = 20;
    std::uint64_t reserve_gpu_floor = 512ull << 20;
    std::uint32_t reserve_gpu_percent = 25;
    std::uint32_t thread_ceiling = 4;          // 0 disables admission
    int approved_gpu_layers = 0;               // operator-approved ceiling (existing --gpu-layers)
    bool allow_cpu_fallback = false;           // existing explicit fallback permission
    bool require_known_memory = false;         // refuse loads when RAM telemetry is unknown
    std::uint64_t sample_max_age_ms = 2000;
};

struct ModelFootprint {
    std::uint64_t file_bytes = 0;              // GGUF size (NOT a peak RSS estimate)
    std::uint64_t kv_bytes = 0;                // estimated KV cache
    std::uint64_t scratch_bytes = 0;           // estimated compute/scratch buffers
    bool weights_memory_mapped = true;         // llama.cpp default: demand-paged weights
};

struct LoadAdmission {
    bool admit = false;
    DiagnosticCode diagnostic = DiagnosticCode::None;
    std::uint32_t threads = 1;
    int gpu_layers = 0;                        // <= approved_gpu_layers, never more
    bool memory_known = false;
    bool warning = false;
    std::string reason;                        // bounded, no paths
};

std::uint32_t target_threads(const CapSample& s, const ResourcePolicy& p) noexcept;
std::uint64_t ram_reserve(const CapSample& s, const ResourcePolicy& p) noexcept;
std::uint64_t gpu_reserve(const CapSample& s, const ResourcePolicy& p) noexcept;
bool sample_fresh(const CapSample& s, const ResourcePolicy& p, std::uint64_t now_ms) noexcept;
// new_room = min(sat_sub(config_ceiling, reservations), sat_sub(available, reserve + pending)).
// nullopt when availability is unknown or stale.
std::optional<std::uint64_t> ram_room(const CapSample& s, const ResourcePolicy& p, std::uint64_t reservations,
                                      std::uint64_t pending, std::uint64_t now_ms) noexcept;
std::uint64_t estimate_kv_bytes(std::uint32_t layers, std::uint32_t context, std::uint32_t kv_width_k,
                                std::uint32_t kv_width_v, std::uint32_t bytes_per_element = 2) noexcept;
LoadAdmission admit_model_load(const CapSample& s, const ResourcePolicy& p, const ModelFootprint& f,
                               std::uint64_t now_ms) noexcept;
// True when known, fresh telemetry shows available RAM below the reserve (stop cooperatively).
bool memory_pressure(const CapSample& s, const ResourcePolicy& p, std::uint64_t now_ms) noexcept;
std::string describe_admission(const LoadAdmission& a);

// One active decode lease per worker; a second admission is Busy, never queued forever.
class LeaseRegistry {
public:
    bool try_acquire() noexcept { bool expected = false; return held_.compare_exchange_strong(expected, true); }
    void release() noexcept { held_.store(false); }
    bool held() const noexcept { return held_.load(); }
private:
    std::atomic<bool> held_{false};
};
class LeaseGuard {
public:
    explicit LeaseGuard(LeaseRegistry& r) noexcept : r_(r), ok_(r.try_acquire()) {}
    ~LeaseGuard() { if (ok_) r_.release(); }
    LeaseGuard(const LeaseGuard&) = delete;
    LeaseGuard& operator=(const LeaseGuard&) = delete;
    bool acquired() const noexcept { return ok_; }
private:
    LeaseRegistry& r_;
    bool ok_;
};

// Host adapter: Linux (/proc/meminfo MemTotal/MemAvailable, sched_getaffinity) and Windows
// (GlobalMemoryStatusEx, GetProcessAffinityMask). Unknown fields stay empty. VRAM is supplied
// separately by the model backend (it owns the device query).
CapSample sample_host(std::uint64_t now_ms);

} // namespace nanshe::core
#endif

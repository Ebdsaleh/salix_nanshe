#pragma once
// Portable operator-controlled layer policy. Does not load a device or model.
#include <string_view>

namespace nanshe::engine::llama {
constexpr int MaxRequestedGpuLayers = 128;
struct GpuOffloadPolicy {
    int layers = 0; // Zero always means CPU-only.
    bool allow_cpu_fallback = false; // Never silently downgrade GPU requests.
};
bool parse_gpu_layers(std::string_view text, int& output) noexcept;
bool valid_gpu_policy(const GpuOffloadPolicy& policy) noexcept;
}

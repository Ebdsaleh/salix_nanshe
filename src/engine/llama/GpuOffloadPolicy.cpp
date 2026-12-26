#include <engine/llama/GpuOffloadPolicy.h>

namespace nanshe::engine::llama {
bool parse_gpu_layers(std::string_view text, int& output) noexcept {
    if (text.empty() || text.size() > 3) return false;
    int number = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        number = number * 10 + (c - '0');
        if (number > MaxRequestedGpuLayers) return false;
    }
    output = number; // Atomic on error: the output stays untouched.
    return true;
}
bool valid_gpu_policy(const GpuOffloadPolicy& policy) noexcept {
    return policy.layers >= 0 && policy.layers <= MaxRequestedGpuLayers &&
           (policy.layers > 0 || !policy.allow_cpu_fallback);
}
}

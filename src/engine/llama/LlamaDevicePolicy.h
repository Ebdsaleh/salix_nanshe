#pragma once

#include <llama.h>
#include <ggml-backend.h>
#include <cstddef>

namespace nanshe::engine::llama::detail {

// Backend has one process lifetime, not one init/free pair per engine instance.
struct BackendLifetime {
    BackendLifetime() { llama_backend_init(); }
    ~BackendLifetime() { llama_backend_free(); }
};
inline void ensure_backend() {
    static BackendLifetime backend;
    (void) backend;
}

inline ggml_backend_dev_t selected_cuda() {
#if NANSHE_WITH_CUDA
    if (!llama_supports_gpu_offload()) return nullptr;
    auto reg = ggml_backend_reg_by_name("CUDA");
    if (!reg || !ggml_backend_reg_dev_count(reg)) return nullptr;
    auto dev = ggml_backend_reg_dev_get(reg, 0);
    return dev && ggml_backend_dev_type(dev) == GGML_BACKEND_DEVICE_TYPE_GPU ? dev : nullptr;
#else
    return nullptr;
#endif
}

struct DeviceProbe {
    ggml_backend_dev_t device = nullptr;
    std::size_t free_bytes = 0;
    std::size_t total_bytes = 0;
};

inline DeviceProbe observe_device(ggml_backend_dev_t device) noexcept {
    DeviceProbe probe{device};
    if (device) ggml_backend_dev_memory(device, &probe.free_bytes, &probe.total_bytes);
    return probe;
}

} // namespace nanshe::engine::llama::detail

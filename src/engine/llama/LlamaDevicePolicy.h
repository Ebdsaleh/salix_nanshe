#pragma once

#include <llama.h>
#include <ggml-backend.h>
#include <cstddef>
#include <bitset>
#include <charconv>
#include <climits>
#include <string_view>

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


// llama.cpp uses one slot per repeating block plus the output projection.
// Count distinct weight-bearing matrix operations, never allocation deltas,
// intent flags, graph copies or repeated use of a single transformer block.
struct CudaWork {
    ggml_backend_dev_t device = nullptr;
    int blocks = 0, expected = 0;
    std::bitset<128> seen{};
    unsigned prefill_layers = 0, decode_layers = 0;
    bool rejected = false;

    void begin() noexcept { seen.reset(); }
    void mark(std::string_view weight) noexcept {
        if (expected < 1 || expected > 128 || blocks < 1 || blocks >= INT_MAX) return;
        if (weight == "output.weight" || weight == "token_embd.weight") {
            seen.set(0); // tied output embeddings are a matrix product, input is GET_ROWS
            return;
        }
        if (weight.substr(0, 4) != "blk.") return;
        int block = -1;
        const auto end = weight.data() + weight.size();
        const auto parsed = std::from_chars(weight.data() + 4, end, block);
        if (parsed.ec != std::errc{} || parsed.ptr == end || *parsed.ptr != '.' ||
            block < 0 || block >= blocks) return;
        const int slot = blocks - block;
        if (slot < expected) seen.set(static_cast<std::size_t>(slot));
    }
    bool local(ggml_backend_buffer_t buffer) const noexcept {
        if (!device || !buffer) return false;
        const auto type = ggml_backend_buffer_get_type(buffer);
        return type && !ggml_backend_buft_is_host(type) && ggml_backend_buft_get_device(type) == device;
    }
    static bool observe(ggml_tensor* node, bool ask, void* opaque) noexcept {
        // The scheduler asks before submission. Do not split the graph at
        // individual ops. Commit these observations only after successful sync.
        if (!ask) return true;
        auto& self = *static_cast<CudaWork*>(opaque);
        if (node && (node->op == GGML_OP_MUL_MAT || node->op == GGML_OP_MUL_MAT_ID)) {
            const auto* weight = node->src[0];
            if (weight && self.local(weight->buffer) && self.local(node->buffer) &&
                ggml_backend_buffer_get_usage(weight->buffer) == GGML_BACKEND_BUFFER_USAGE_WEIGHTS)
                self.mark(weight->name);
        }
        return false;
    }
    bool finish(bool prefill, bool logits) noexcept {
        // Intermediate prompt slices may omit the last projection.
        if (!logits) return true;
        const auto count = static_cast<unsigned>(seen.count());
        if (!count || static_cast<int>(count) != expected) {
            rejected = true;
            return false;
        }
        (prefill ? prefill_layers : decode_layers) = count;
        return true;
    }
    int execute(llama_context* ctx, llama_batch batch, bool prefill, bool logits) {
        if (!device) return llama_decode(ctx, batch);
        begin();
        const int rc = llama_decode(ctx, batch);
        if (rc != 0) return rc;
        llama_synchronize(ctx);
        return finish(prefill, logits) ? 0 : -1;
    }
};

} // namespace nanshe::engine::llama::detail

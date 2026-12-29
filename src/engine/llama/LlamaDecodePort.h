#pragma once

#include <core/GenerationTurn.h>
#include <llama.h>
#include "LlamaDevicePolicy.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace nanshe::engine::llama::detail {

struct Batch {
    explicit Batch(int32_t capacity) : value(llama_batch_init(capacity, 0, 1)) {}
    ~Batch() { llama_batch_free(value); }
    Batch(const Batch&) = delete;
    Batch& operator=(const Batch&) = delete;
    llama_batch value;
    bool valid() const {
        return value.token != nullptr && value.pos != nullptr &&
               value.n_seq_id != nullptr && value.seq_id != nullptr &&
               value.logits != nullptr;
    }
};

using Sampler = std::unique_ptr<llama_sampler, decltype(&llama_sampler_free)>;

inline std::string token_piece(const llama_vocab* vocab, llama_token token, std::size_t limit) {
    char small[256];
    const int32_t written = llama_token_to_piece(
        vocab, token, small, static_cast<int32_t>(sizeof(small)), 0, false);
    if (written >= 0) {
        if (static_cast<std::size_t>(written) > limit) return {};
        return std::string(small, static_cast<std::size_t>(written));
    }
    const auto needed = static_cast<std::size_t>(-static_cast<std::int64_t>(written));
    if (needed == 0 || needed > limit) return {};
    std::vector<char> buffer(needed);
    const int32_t count = llama_token_to_piece(
        vocab, token, buffer.data(), static_cast<int32_t>(buffer.size()), 0, false);
    if (count < 0 || static_cast<std::size_t>(count) > buffer.size()) return {};
    return std::string(buffer.data(), static_cast<std::size_t>(count));
}

// llama.cpp adapter for the portable GenerationTurn loop (adaptive checkpoint 01).
struct LlamaTokenBackend final : nanshe::core::ITokenBackend {
    LlamaTokenBackend(llama_context* c, const llama_vocab* v, llama_sampler* s, Batch& b,
                      std::size_t limit, CudaWork& work)
        : cuda(work), context(c), vocab(v), sampler(s), batch(b), max_piece_bytes(limit) {}
    CudaWork& cuda;
    llama_context* context;
    const llama_vocab* vocab;
    llama_sampler* sampler;
    Batch& batch;
    const std::size_t max_piece_bytes;
    bool sample_failed = false;
    bool sample(std::int32_t& token) override {
        const llama_token t = llama_sampler_sample(sampler, context, -1);
        if (t < 0) { sample_failed = true; return false; }
        token = t;
        return true;
    }
    bool end_of_generation(std::int32_t token) const override { return llama_vocab_is_eog(vocab, token); }
    bool piece(std::int32_t token, std::string& out) override {
        out = token_piece(vocab, token, max_piece_bytes);
        return true;
    }
    bool decode(std::int32_t token, std::uint32_t position) override {
        batch.value.n_tokens = 1;
        batch.value.token[0] = token;
        batch.value.pos[0] = static_cast<llama_pos>(position);
        batch.value.n_seq_id[0] = 1;
        batch.value.seq_id[0][0] = 0;
        batch.value.logits[0] = 1;
        return cuda.execute(context, batch.value, false, true) == 0;
    }
};

// Caller bounds the slice and owns cancellation, decode and accounting.
inline void fill_prefill(Batch& batch, const std::vector<llama_token>& tokens,
                         std::size_t offset, std::size_t take) noexcept {
    for (std::size_t i = 0; i < take; ++i) {
        const auto index = offset + i;
        batch.value.token[i] = tokens[index];
        batch.value.pos[i] = static_cast<llama_pos>(index);
        batch.value.n_seq_id[i] = 1;
        batch.value.seq_id[i][0] = 0;
        batch.value.logits[i] = (index + 1 == tokens.size()) ? 1 : 0;
    }
    batch.value.n_tokens = static_cast<int32_t>(take);
}

} // namespace nanshe::engine::llama::detail

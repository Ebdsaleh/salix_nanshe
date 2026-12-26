#ifndef SALIX_NANSHE_GENERATION_TURN_H
#define SALIX_NANSHE_GENERATION_TURN_H
// Worker-owned generation turn (adaptive checkpoints 01 and 05). The decode loop itself is
// portable and runs against an ITokenBackend port, so EOG / budget / context / cancel /
// deadline / byte / UTF-8 behaviour is testable with a scripted backend. The llama.cpp adapter
// lives in Llama_Engine.
//
// Invariants:
//  * each token is sampled once; a token sampled at a slice boundary is held ("pending") and
//    decoded exactly once, before the next sample, so a same-turn continuation resumes the
//    same KV state without re-prompting;
//  * the body only grows by exact appends of complete UTF-8 code points; an incomplete
//    trailing sequence is staged and, at a final stop, withheld and counted, never torn;
//  * boundary precedence: cancellation, deadline, resource pressure, total budget, slice
//    budget, then context, decode, sample.
#include <core/GenerationOutcome.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace nanshe::core {

class IMonoClock {
public:
    virtual ~IMonoClock() = default;
    virtual std::uint64_t now_ms() const = 0;
};
class SteadyMonoClock final : public IMonoClock {
public:
    std::uint64_t now_ms() const override;
};

class ITokenBackend {
public:
    virtual ~ITokenBackend() = default;
    // Sample from the logits of the last decode/prefill. False: backend failure.
    virtual bool sample(std::int32_t& token) = 0;
    virtual bool end_of_generation(std::int32_t token) const = 0;
    // Text bytes for a token (may be a partial UTF-8 sequence). False: invalid token.
    virtual bool piece(std::int32_t token, std::string& out) = 0;
    // Feed a sampled token into the KV cache at `position`. False: decode failure.
    virtual bool decode(std::int32_t token, std::uint32_t position) = 0;
};

struct TurnLimits {
    std::uint32_t total_tokens = 128;        // accepted tokens for the whole turn
    std::uint64_t max_body_bytes = 65536;    // canonical body ceiling
    std::uint64_t deadline_ms = 0;           // absolute (IMonoClock); 0 = none
};

class GenerationTurn final {
public:
    GenerationTurn(ITokenBackend& backend, const IMonoClock& clock, std::uint32_t prompt_tokens,
                   std::uint32_t context_capacity, TurnLimits limits);
    void set_preview(const std::function<void(std::string_view)>* fn) noexcept { preview_ = fn; }
    // Runs one slice of at most `slice_tokens` accepted tokens. Returns why it stopped.
    StopReason advance(std::uint32_t slice_tokens, const std::atomic<bool>* cancel = nullptr,
                       const std::function<bool()>* pressure = nullptr);
    // Whether a further slice of the SAME turn may run (last stop was StepBudget, the turn is
    // healthy and the last slice made progress). `why` explains a refusal.
    bool continuable(StopReason& why) const;
    // Final, immutable result. `last` is the last slice stop; StepBudget is mapped to the
    // reason continuation could not proceed (or TotalTokens when budget/slices ran out).
    GenerationResult finalize(StopReason last, StopReason continuation_declined, TaskIntent intent,
                              BackendKind backend);
    const std::string& body() const noexcept { return body_; }
    const GenerationCounters& counters() const noexcept { return counters_; }
    std::uint64_t last_slice_bytes() const noexcept { return last_slice_bytes_; }
    bool repeated_last_slice() const noexcept { return repeated_; }
    std::uint64_t first_token_ms() const noexcept { return first_token_ms_; }
private:
    bool commit(StopReason& stop);
    ITokenBackend& backend_;
    const IMonoClock& clock_;
    TurnLimits limits_;
    GenerationCounters counters_;
    std::uint32_t position_ = 0;          // next KV position
    bool pending_ = false;
    std::int32_t pending_token_ = 0;
    bool broken_ = false;                 // decode/invalid/context: no continuation
    const std::function<void(std::string_view)>* preview_ = nullptr;
    std::string body_;
    std::string staging_;                 // incomplete UTF-8 tail (<= 3 bytes after commit)
    std::vector<std::size_t> staged_ends_;// end offsets (within staging) of staged nonempty pieces
    std::uint64_t last_slice_bytes_ = 0;
    std::string previous_slice_, current_slice_;
    bool repeated_ = false;
    std::uint64_t start_ms_ = 0, first_token_ms_ = 0;
    bool first_token_seen_ = false;
    StopReason last_stop_ = StopReason::None;
};

// Drives one turn: the first slice, then up to `max_continuations` same-turn slices while
// the turn stays continuable, then a single finalization. Portable (adaptive checkpoint 05).
struct ContinuationPlan {
    std::uint32_t first_tokens = 128;
    std::uint32_t step_tokens = 128;
    std::uint32_t max_continuations = 0;
};
GenerationResult run_generation_turn(GenerationTurn& turn, const ContinuationPlan& plan, TaskIntent intent,
                                     BackendKind backend, const std::atomic<bool>* cancel = nullptr,
                                     const std::function<bool()>* pressure = nullptr);

} // namespace nanshe::core
#endif

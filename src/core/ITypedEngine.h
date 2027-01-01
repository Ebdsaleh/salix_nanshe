#ifndef SALIX_NANSHE_ITYPED_ENGINE_H
#define SALIX_NANSHE_ITYPED_ENGINE_H
// Optional typed seam next to IEngine (adaptive checkpoints 01 and 07). An engine that
// implements it reports a GenerationResult (typed stop/outcome/counters, replay bytes) and
// observes cooperative cancellation / pressure at token boundaries. IEngine callers are
// unaffected.
#include <core/GenerationOutcome.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string_view>

namespace nanshe::core {
// Synchronous stage observation. Numbers describe the plan, not usage.
struct ResidentBudget {
    std::uint32_t context = 0, output = 0, wall_ms = 0;
    std::uint32_t effective = 0, available = 0, slice = 0;
    std::uint64_t deadline_ms = 0, planned_ms = 0;
};
struct TypedTurnOptions {
    bool adaptive = false;                       // false: exact legacy 128-token budget
    TaskIntent intent = TaskIntent::QuickChat;   // TRUSTED: from the operator's own text or tool
    std::uint64_t client_max_body_bytes = 0;     // 0 = service ceiling
    std::uint64_t client_deadline_ms = 0;        // absolute SteadyMonoClock ms, 0 = none
    const std::atomic<bool>* cancel = nullptr;
    const std::function<bool()>* pressure = nullptr;
    std::uint32_t max_total_tokens = 0;          // stage/parent ceiling on generated tokens, 0 = none
    const std::function<void(std::string_view)>* preview = nullptr;
    ResidentBudget* resident_budget = nullptr;
    bool resident_automatic = false; // trusted launch policy, independent of pressure reductions
};
// Identity of the loaded model (NANSHE-INTERRUPTIBLE-INFERENCE-M01). `load_serial` increases
// on every successful load and `unload_count` on every unload of a loaded model, so a caller
// can prove that a cancelled request neither reloaded nor unloaded the weights. `model` is an
// opaque handle for identity comparison only. Safe to read from any thread.
struct ModelResidency {
    bool reported = false;   // false: this engine does not report residency
    bool loaded = false;
    std::uint64_t load_serial = 0;
    std::uint64_t unload_count = 0;
    const void* model = nullptr;
};
class ITypedEngine {
public:
    virtual ~ITypedEngine() = default;
    virtual ModelResidency residency() const noexcept { return {}; }
    virtual GenerationResult generate_turn(std::string_view prompt, const TypedTurnOptions& options) = 0;
    // Internal BICP stage turn (core/StagePrompt.h): stateless, isolated from the conversation
    // history, always adaptive-planned on actual tokens. Engines without it refuse.
    virtual GenerationResult generate_stage(std::string_view system, std::string_view user,
                                            const TypedTurnOptions& options) {
        (void)system; (void)user;
        GenerationResult r;
        r.outcome = TurnOutcome::Refused;
        r.stop = StopReason::AdmissionRefused;
        r.failure = InferenceFailureCode::InvalidInput;
        r.diagnostic = DiagnosticCode::UnsupportedProfile;
        r.intent = options.intent;
        return r;
    }
    // Appends one finished exchange to the conversation history (bounded replay projection of
    // `assistant`, marked incomplete when `partial`). No inference. Engines without history: false.
    virtual bool record_turn(std::string_view user, std::string_view assistant, bool partial) {
        (void)user; (void)assistant; (void)partial;
        return false;
    }
};
} // namespace nanshe::core
#endif

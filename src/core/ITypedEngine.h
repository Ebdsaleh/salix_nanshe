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
struct TypedTurnOptions {
    bool adaptive = false;                       // false: exact legacy 128-token budget
    TaskIntent intent = TaskIntent::QuickChat;   // TRUSTED: from the operator's own text or tool
    std::uint64_t client_max_body_bytes = 0;     // 0 = service ceiling
    std::uint64_t client_deadline_ms = 0;        // absolute SteadyMonoClock ms, 0 = none
    const std::atomic<bool>* cancel = nullptr;
    const std::function<bool()>* pressure = nullptr;
    std::uint32_t max_total_tokens = 0;          // stage/parent ceiling on generated tokens, 0 = none
};
class ITypedEngine {
public:
    virtual ~ITypedEngine() = default;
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

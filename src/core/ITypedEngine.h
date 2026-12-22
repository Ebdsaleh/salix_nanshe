#ifndef SALIX_NANSHE_ITYPED_ENGINE_H
#define SALIX_NANSHE_ITYPED_ENGINE_H
// Optional typed seam next to IEngine (adaptive checkpoint 01). An engine that implements it
// reports a GenerationResult (typed stop/outcome/counters) and observes a cooperative
// cancellation flag at token boundaries. Existing IEngine callers are unaffected.
#include <core/GenerationOutcome.h>
#include <atomic>
#include <string_view>

namespace nanshe::core {
class ITypedEngine {
public:
    virtual ~ITypedEngine() = default;
    virtual GenerationResult generate_turn(std::string_view prompt, const std::atomic<bool>* cancel) = 0;
};
} // namespace nanshe::core
#endif

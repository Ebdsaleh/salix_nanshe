#ifndef SALIX_NANSHE_INFERENCE_FAILURE_H
#define SALIX_NANSHE_INFERENCE_FAILURE_H

#include <cstdint>
#include <exception>

namespace nanshe::core {

// Only fixed, non-sensitive failure categories cross the worker boundary.
// No model output, local paths, prompts or raw backend exceptions.
enum class InferenceFailureCode : std::uint8_t {
    None,
    InvalidInput,
    ModelUnavailable,
    FormatRejected,
    ContextLimit,
    BackendError,
    EmptyOutput,
    UnsafeOutput,
    OutputTooLarge
};

class InferenceFailure final : public std::exception {
public:
    explicit InferenceFailure(InferenceFailureCode code) noexcept : code_(code) {}
    InferenceFailureCode code() const noexcept { return code_; }
    const char* what() const noexcept override { return "inference request failed"; }
private:
    InferenceFailureCode code_;
};

} // namespace nanshe::core
#endif

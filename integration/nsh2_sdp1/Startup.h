#pragma once
#include "Service.h"
#include <filesystem>

namespace interop {
// Exit diagnostics for opt-in local supervision only. Never an NSH2 Final.
enum class Start : unsigned {
    Ready = 0,
    Missing = 40,
    FileType,
    FileRead,
    Header,
    Metadata,
    Profile,
    Context,
    Backend,
    Cuda,
    Telemetry,
    Weights,
    Reservation,
    Pressure,
    DeviceBudget,
    Cancelled,
    Timeout,
    Allocation,
    ModelLoad,
    Vocab,
    ContextLoad,
    Changed,
    Internal
};
const char *reason(Start code) noexcept;
struct StartupError {
    Start code;
};
inline void demand(bool ok, Start code) {
    if (!ok)
        throw StartupError{code};
}

// Classify before logging. Even the allocation-failure path needs no string construction.
template <class Load> Start attempt(Load &&run) noexcept {
    try {
        run();
        return Start::Ready;
    } catch (StartupError e) {
        return e.code;
    } catch (const std::bad_alloc &) {
        return Start::Allocation;
    } catch (const std::filesystem::filesystem_error &) {
        return Start::FileRead;
    } catch (...) {
        return Start::Internal;
    }
}

using CancelCheck = std::function<bool()>;
struct Startup {
    Id deadline;
    CancelCheck cancelled;
    void check() const;
};
struct Footprint {
    Id bytes = 0, kv = 0;
    unsigned training = 0, layers = 0;
    std::string chatTemplate{};
    // Conservative working allowance. The runtime may use more.
    static constexpr Id scratch = Id{64} << 20;
    Id reservation() const;
};
core::CapSample capacity(Id now);
core::LoadAdmission reserve(const ModelPolicy &, const Footprint &, const core::CapSample &, Id now);
Footprint inspect(const std::filesystem::path &, const ModelPolicy &, const Startup &);
} // namespace interop

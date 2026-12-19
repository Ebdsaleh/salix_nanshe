#pragma once
#include <chrono>
#include <cstdint>
namespace salix::datapacket {
// Injected monotonic time source in milliseconds. Never wall-clock time.
// Clock-domain rule: any two components that compare timestamps (for example the
// attestation signer and the replay ledger) must read the SAME clock domain.
// steady_clock epochs are not comparable across machines, and are not guaranteed to
// be comparable across processes; a future out-of-process signer must not rely on
// this assumption.
class IMonotonicClock {
public:
    virtual ~IMonotonicClock() = default;
    virtual std::uint64_t now_ms() const = 0;
};
// std::chrono::steady_clock adapter (portable ISO C++17).
class SteadyClock final : public IMonotonicClock {
public:
    std::uint64_t now_ms() const override {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }
};
} // namespace salix::datapacket

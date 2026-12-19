#pragma once
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>
namespace salix::datapacket {
// Injected monotonic time source (milliseconds). Never wall-clock time.
class IMonotonicClock {
public:
    virtual ~IMonotonicClock() = default;
    virtual std::uint64_t now_ms() const = 0;
};
// std::chrono::steady_clock adapter.
class SteadyClock final : public IMonotonicClock {
public:
    std::uint64_t now_ms() const override;
};

inline constexpr std::size_t MaxReplayEntries = 65536;
inline constexpr std::uint64_t MaxReplayLifetimeMs = 600000;

struct ReplayPolicy {
    std::size_t max_entries = 1024;          // hard memory budget: 16 bytes per entry, reserved up front
    std::uint64_t lifetime_ms = 120000;      // how long an attestation stays acceptable
};

enum class ReplayVerdict {
    Accepted,
    Replay,              // nonce already consumed within its lifetime
    Expired,             // now - issued_at > lifetime
    FutureTimestamp,     // issued_at > now (invalid on one monotonic clock)
    ClockRegression,     // clock went backwards; fail closed, state untouched
    CapacityExhausted,   // ledger full of unexpired nonces; nothing is evicted
    InvalidNonce,        // zero
    InvalidConfiguration // bad policy; ledger rejects everything
};

// Bounded replay guard with deterministic semantics:
//  * An attestation issued at time I is acceptable for now in [I, I + lifetime].
//  * An accepted nonce is remembered until now > I + lifetime. From that moment the
//    same attestation is rejected as Expired by the timestamp check alone, so
//    dropping the entry cannot open a replay window. No entry is ever evicted
//    earlier. When the ledger is full of unexpired entries, new attestations are
//    refused (CapacityExhausted) instead of evicting.
//  * A backwards clock reading is refused and does not change any state.
// Thread-safe; one ledger can be shared by several pipelines. Memory is bounded by
// max_entries (no allocation after construction). Not persisted: a restart forgets
// nonces, so cross-restart replay inside the lifetime is NOT covered (and a
// restarted signer's counter also restarts); keep lifetimes short.
class NonceLedger {
public:
    NonceLedger(const IMonotonicClock& clock, ReplayPolicy policy);
    NonceLedger(const NonceLedger&) = delete;
    NonceLedger& operator=(const NonceLedger&) = delete;
    bool valid() const noexcept { return valid_; }
    ReplayVerdict consume(std::uint64_t nonce, std::uint64_t issued_at_ms);
    std::size_t size() const;
    std::size_t capacity() const noexcept { return policy_.max_entries; }
private:
    struct Entry { std::uint64_t nonce; std::uint64_t issued_at_ms; };
    const IMonotonicClock& clock_;
    ReplayPolicy policy_;
    bool valid_ = false;
    mutable std::mutex mutex_;
    std::vector<Entry> entries_;   // sorted by nonce
    std::uint64_t last_now_ms_ = 0;
    bool seen_time_ = false;
};
} // namespace salix::datapacket

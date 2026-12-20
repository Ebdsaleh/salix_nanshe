#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <datapacket/MonotonicClock.h>

namespace salix::datapacket {
// Offline DNS resolution and IP-pinning contract (portable ISO C++17).
// This header performs NO DNS, socket or file I/O. A real resolver is a platform
// adapter implementing IResolver; tests inject scripted resolvers. A passing pin
// here is a statement about what the transport ADAPTER reports and what policy
// allows; it is not proof that a real socket was pinned (that needs a platform
// adapter and native integration validation).
//
// Policy summary (IPv4 only, as in v1; IPv6 fails closed):
//  * The WHOLE answer set must be non-empty, at most MaxPinnedAnswers, free of
//    duplicates, and every address must be public. One disallowed answer rejects the
//    whole set (a mixed public/private answer is the classic rebinding setup).
//  * The pinned address is the FIRST answer in resolver order. There is no
//    fallback to a later answer; failing to connect fails the fetch, and any retry
//    must resolve and validate again.
//  * The connected peer must equal the pinned address.
//  * A resolution is usable for dialing only for MaxResolutionAgeMs; every redirect
//    hop must resolve again after the previous hop connected.
inline constexpr std::size_t MaxPinnedAnswers = 8;
inline constexpr std::uint64_t MaxResolutionAgeMs = 10000;   // resolve -> dial
inline constexpr std::uint64_t MaxDialToIssueMs = 120000;    // dial -> attestation

enum class ResolveStatus { Ok, NotFound, Failed };
struct ResolverAnswer {
    std::vector<std::string> addresses;   // resolver order is preserved
};
class IResolver {
public:
    virtual ~IResolver() = default;
    // Safe default: no resolution authority. Core code never resolves by itself.
    virtual ResolveStatus resolve(const std::string&, ResolverAnswer& out) {
        out = ResolverAnswer{};
        return ResolveStatus::Failed;
    }
};

enum class PinVerdict {
    Pinned,            // success
    InvalidUrl,        // not a canonical HTTPS URL accepted by policy
    InvalidPolicy,
    ResolverFailed,
    NotFound,
    NoAnswers,
    TooManyAnswers,
    DisallowedAddress, // any answer not public, malformed, or IPv6
    DuplicateAddress,
    ClockFault,        // monotonic clock went backwards
    Stale,             // resolution too old to dial
    Changed,           // a fresh resolution differs from the pin: pin again
    PeerMismatch       // connected peer is not the pinned address
};

// Pure, deterministic validation of a complete answer set. Shared by the resolver
// side and by the pipeline, so both apply the same rule to the same bytes.
PinVerdict validate_answers(const std::vector<std::string>& answers) noexcept;

// Immutable pin produced by AddressPinner.
class AddressPin {
public:
    bool valid() const noexcept { return !address_.empty(); }
    const std::string& host() const noexcept { return host_; }
    const std::vector<std::string>& answers() const noexcept { return answers_; }
    const std::string& address() const noexcept { return address_; }
    std::uint64_t resolved_at_ms() const noexcept { return resolved_at_ms_; }
    bool accepts_peer(const std::string& connected) const noexcept {
        return valid() && connected == address_;
    }
private:
    friend class AddressPinner;
    std::string host_, address_;
    std::vector<std::string> answers_;
    std::uint64_t resolved_at_ms_ = 0;
};

struct PinPolicy {
    std::uint64_t max_age_ms = MaxResolutionAgeMs;   // 1 .. MaxResolutionAgeMs
};

// One pinner per fetch (not thread-safe). Fails closed on every uncertainty.
class AddressPinner {
public:
    AddressPinner(const IMonotonicClock& clock, IResolver& resolver, PinPolicy policy = {})
        : clock_(clock), resolver_(resolver), policy_(policy) {}
    // Parse, resolve, validate the whole set and select the first answer.
    PinVerdict pin(const std::string& url, AddressPin& out);
    // Resolve again; Pinned only if the validated fresh set equals the pinned set
    // exactly. Any other validated set is Changed (the caller must pin() again and
    // never adopts the new set silently).
    PinVerdict revalidate(const AddressPin& pin);
    // Call immediately before dialing: Pinned if fresh, Stale or ClockFault otherwise.
    PinVerdict check_fresh(const AddressPin& pin);
    // Pure freshness decision against a caller-supplied monotonic timestamp (no clock sample, no
    // state). A caller that authorises a dial from ONE final timestamp uses this so freshness,
    // deadlines and the recorded dial time are all judged at the same instant. Pinned at
    // age == max_age_ms (inclusive); Stale beyond it; ClockFault if `now` precedes the resolution.
    PinVerdict check_fresh_at(const AddressPin& pin, std::uint64_t now) const noexcept;
    PinVerdict check_peer(const AddressPin& pin, const std::string& connected) const noexcept;
private:
    bool tick(std::uint64_t& now);
    const IMonotonicClock& clock_;
    IResolver& resolver_;
    PinPolicy policy_;
    std::uint64_t last_ms_ = 0;
    bool seen_ = false;
};
} // namespace salix::datapacket

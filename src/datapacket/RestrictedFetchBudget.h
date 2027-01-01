#pragma once
#include <cstddef>
#include <cstdint>

namespace salix::datapacket {
// Portable pre-I/O budget. No DNS, socket, TLS, file or network authority.
// The future transport must call these gates using a monotonic clock BEFORE
// following redirects, accepting chunks or exposing content to quarantine.
inline constexpr std::size_t RestrictedMaxItemBytes = 1024u * 1024u;
struct RestrictedFetchLimits {
    std::size_t max_bytes = RestrictedMaxItemBytes;
    unsigned max_redirects = 4;
    std::uint64_t connect_timeout_ms = 10000;
    std::uint64_t total_timeout_ms = 30000;
};
// The one authority for what a limits set may contain. The budget, the driver and every
// redirect walker call this, so no component can accept a set another would refuse.
// Zero where prohibited, values above the hard ceilings, and a total shorter than one
// connect window are all invalid. (Unsigned fields cannot be negative.)
inline constexpr unsigned MaxRedirectsCeiling = 4;
inline constexpr std::uint64_t MaxConnectTimeoutMs = 30000;
inline constexpr std::uint64_t MaxTotalTimeoutMs = 120000;
inline bool limits_valid(const RestrictedFetchLimits& l) noexcept {
    return l.max_bytes != 0 && l.max_bytes <= RestrictedMaxItemBytes &&
           l.max_redirects <= MaxRedirectsCeiling &&
           l.connect_timeout_ms != 0 && l.connect_timeout_ms <= MaxConnectTimeoutMs &&
           l.total_timeout_ms >= l.connect_timeout_ms && l.total_timeout_ms <= MaxTotalTimeoutMs;
}
// True when a walker enforcing `walker` can never allow more than `authority` allows.
// max_bytes is not compared: a walker reports hops, it does not retain body bytes.
inline bool limits_within(const RestrictedFetchLimits& walker,
                          const RestrictedFetchLimits& authority) noexcept {
    return limits_valid(walker) && limits_valid(authority) &&
           walker.max_redirects <= authority.max_redirects &&
           walker.connect_timeout_ms <= authority.connect_timeout_ms &&
           walker.total_timeout_ms <= authority.total_timeout_ms;
}

class RestrictedFetchBudget final {
public:
    bool begin(std::size_t declared_max, RestrictedFetchLimits limits,
               std::uint64_t now_ms, bool cancelled = false) noexcept {
        if (phase_ != Phase::Idle) return fail();
        if (cancelled || declared_max == 0 ||
            declared_max > RestrictedMaxItemBytes || !limits_valid(limits)) return fail();
        max_bytes_ = declared_max < limits.max_bytes ? declared_max : limits.max_bytes;
        limits_ = limits;
        start_ms_ = now_ms;
        hop_start_ms_ = now_ms;
        phase_ = Phase::Connecting;
        return true;
    }
    bool connected(std::uint64_t now_ms, bool cancelled = false) noexcept {
        if (phase_ != Phase::Connecting || !alive(now_ms, cancelled) ||
            now_ms < hop_start_ms_ ||
            now_ms - hop_start_ms_ > limits_.connect_timeout_ms) return fail();
        phase_ = Phase::Connected;
        return true;
    }
    bool redirect(std::uint64_t now_ms, bool cancelled = false) noexcept {
        // A redirect cannot carry body bytes into the final response budget.
        if (phase_ != Phase::Connected || bytes_ != 0 ||
            !alive(now_ms, cancelled) || redirects_ >= limits_.max_redirects) return fail();
        ++redirects_;
        hop_start_ms_ = now_ms;
        phase_ = Phase::Connecting;
        return true;
    }
    bool chunk(std::size_t count, std::uint64_t now_ms,
               bool cancelled = false) noexcept {
        if ((phase_ != Phase::Connected && phase_ != Phase::Receiving) ||
            !alive(now_ms, cancelled) || count == 0 ||
            count > max_bytes_ - bytes_) return fail();
        bytes_ += count;
        phase_ = Phase::Receiving;
        return true;
    }
    bool finish(std::uint64_t now_ms, bool cancelled = false) noexcept {
        if (phase_ != Phase::Receiving || bytes_ == 0 ||
            !alive(now_ms, cancelled)) return fail();
        phase_ = Phase::Finished;
        return true;
    }
    std::size_t accepted_bytes() const noexcept { return bytes_; }
    unsigned redirects() const noexcept { return redirects_; }
    bool finished() const noexcept { return phase_ == Phase::Finished; }
    bool failed() const noexcept { return phase_ == Phase::Failed; }
private:
    enum class Phase { Idle, Connecting, Connected, Receiving, Finished, Failed };
    bool fail() noexcept { phase_ = Phase::Failed; return false; }
    bool alive(std::uint64_t now_ms, bool cancelled) const noexcept {
        return !cancelled && now_ms >= start_ms_ &&
               now_ms - start_ms_ <= limits_.total_timeout_ms;
    }
    RestrictedFetchLimits limits_{};
    std::size_t max_bytes_ = 0;
    std::size_t bytes_ = 0;
    unsigned redirects_ = 0;
    std::uint64_t start_ms_ = 0;
    std::uint64_t hop_start_ms_ = 0;
    Phase phase_ = Phase::Idle;
};
} // namespace salix::datapacket

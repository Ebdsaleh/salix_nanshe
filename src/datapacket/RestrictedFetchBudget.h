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
class RestrictedFetchBudget final {
public:
    bool begin(std::size_t declared_max, RestrictedFetchLimits limits,
               std::uint64_t now_ms, bool cancelled = false) noexcept {
        if (phase_ != Phase::Idle) return fail();
        if (cancelled || declared_max == 0 ||
            declared_max > RestrictedMaxItemBytes ||
            limits.max_bytes == 0 || limits.max_bytes > RestrictedMaxItemBytes ||
            limits.max_redirects > 4 || limits.connect_timeout_ms == 0 ||
            limits.connect_timeout_ms > 30000 ||
            limits.total_timeout_ms < limits.connect_timeout_ms ||
            limits.total_timeout_ms > 120000) return fail();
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

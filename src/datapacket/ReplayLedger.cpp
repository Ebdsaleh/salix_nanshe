#include <datapacket/ReplayLedger.h>
#include <algorithm>
#include <chrono>
namespace salix::datapacket {
std::uint64_t SteadyClock::now_ms() const {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

NonceLedger::NonceLedger(const IMonotonicClock& clock, ReplayPolicy policy)
    : clock_(clock), policy_(policy) {
    valid_ = policy_.max_entries > 0 && policy_.max_entries <= MaxReplayEntries &&
             policy_.lifetime_ms > 0 && policy_.lifetime_ms <= MaxReplayLifetimeMs;
    if (valid_) entries_.reserve(policy_.max_entries); // memory budget fixed here
}

ReplayVerdict NonceLedger::consume(std::uint64_t nonce, std::uint64_t issued_at_ms) {
    if (!valid_) return ReplayVerdict::InvalidConfiguration;
    if (nonce == 0) return ReplayVerdict::InvalidNonce;
    std::lock_guard<std::mutex> lock(mutex_);
    const std::uint64_t now = clock_.now_ms();
    if (seen_time_ && now < last_now_ms_) return ReplayVerdict::ClockRegression;
    last_now_ms_ = now;
    seen_time_ = true;
    if (issued_at_ms > now) return ReplayVerdict::FutureTimestamp;
    if (now - issued_at_ms > policy_.lifetime_ms) return ReplayVerdict::Expired;
    // Drop only entries whose attestations are already Expired by the check above.
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
        [&](const Entry& e) { return now - e.issued_at_ms > policy_.lifetime_ms; }),
        entries_.end());
    const auto at = std::lower_bound(entries_.begin(), entries_.end(), nonce,
        [](const Entry& e, std::uint64_t n) { return e.nonce < n; });
    if (at != entries_.end() && at->nonce == nonce) return ReplayVerdict::Replay;
    if (entries_.size() >= policy_.max_entries) return ReplayVerdict::CapacityExhausted;
    entries_.insert(at, Entry{nonce, issued_at_ms});
    return ReplayVerdict::Accepted;
}

std::size_t NonceLedger::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}
} // namespace salix::datapacket

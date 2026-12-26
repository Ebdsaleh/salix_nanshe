// Checkpoint 5 Phase A2: bounded replay ledger. Model-free, deterministic.
#include <datapacket/ReplayLedger.h>
#include "TestClock.h"
#include <atomic>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
using namespace salix::datapacket;
namespace {
ReplayPolicy policy(std::size_t entries, std::uint64_t lifetime) {
    ReplayPolicy p; p.max_entries = entries; p.lifetime_ms = lifetime; return p;
}
bool run(const std::string& s) {
    if (s == "accepts_then_rejects_duplicate") {
        ManualClock c(1000); NonceLedger l(c, policy(8, 100));
        return l.consume(1, 1000) == ReplayVerdict::Accepted &&
               l.consume(1, 1000) == ReplayVerdict::Replay && l.size() == 1;
    }
    if (s == "distinct_nonces_accepted") {
        ManualClock c(1000); NonceLedger l(c, policy(8, 100));
        for (std::uint64_t n = 1; n <= 8; ++n)
            if (l.consume(n, 1000) != ReplayVerdict::Accepted) return false;
        return l.size() == 8;
    }
    if (s == "zero_nonce_rejected") {
        ManualClock c(1000); NonceLedger l(c, policy(8, 100));
        return l.consume(0, 1000) == ReplayVerdict::InvalidNonce && l.size() == 0;
    }
    if (s == "expiry_boundary_inclusive") {
        ManualClock c(1100); NonceLedger l(c, policy(8, 100));
        // age == lifetime is still acceptable; age == lifetime+1 is Expired
        const bool at = l.consume(1, 1000) == ReplayVerdict::Accepted;
        c.now = 1101;
        const bool past = l.consume(2, 1000) == ReplayVerdict::Expired;
        return at && past && l.size() == 1;
    }
    if (s == "expired_attestation_rejected") {
        ManualClock c(5000); NonceLedger l(c, policy(8, 100));
        return l.consume(1, 4000) == ReplayVerdict::Expired && l.size() == 0;
    }
    if (s == "replay_rejected_within_whole_lifetime") {
        ManualClock c(1000); NonceLedger l(c, policy(8, 100));
        if (l.consume(7, 1000) != ReplayVerdict::Accepted) return false;
        for (std::uint64_t t = 1001; t <= 1100; ++t) { // every tick of the lifetime
            c.now = t;
            if (l.consume(7, 1000) != ReplayVerdict::Replay) return false;
        }
        c.now = 1101;  // after the lifetime the same attestation is Expired, never accepted
        return l.consume(7, 1000) == ReplayVerdict::Expired;
    }
    if (s == "future_timestamp_rejected") {
        ManualClock c(1000); NonceLedger l(c, policy(8, 100));
        return l.consume(1, 1001) == ReplayVerdict::FutureTimestamp && l.size() == 0;
    }
    if (s == "clock_regression_fails_closed_without_mutation") {
        ManualClock c(2000); NonceLedger l(c, policy(8, 100));
        if (l.consume(1, 2000) != ReplayVerdict::Accepted) return false;
        c.now = 1999;
        if (l.consume(2, 1999) != ReplayVerdict::ClockRegression) return false;
        if (l.consume(1, 2000) != ReplayVerdict::ClockRegression) return false;
        if (l.size() != 1) return false;
        c.now = 2000; // recovered to the high-water mark: normal again, nonce 1 still known
        return l.consume(1, 2000) == ReplayVerdict::Replay &&
               l.consume(2, 2000) == ReplayVerdict::Accepted;
    }
    if (s == "capacity_exhaustion_fails_closed") {
        ManualClock c(1000); NonceLedger l(c, policy(3, 100));
        for (std::uint64_t n = 1; n <= 3; ++n)
            if (l.consume(n, 1000) != ReplayVerdict::Accepted) return false;
        return l.consume(4, 1000) == ReplayVerdict::CapacityExhausted && l.size() == 3 &&
               l.capacity() == 3;
    }
    if (s == "no_eviction_within_lifetime") {
        ManualClock c(1000); NonceLedger l(c, policy(3, 100));
        for (std::uint64_t n = 1; n <= 3; ++n) (void)l.consume(n, 1000);
        (void)l.consume(4, 1000);           // refused, must not evict anything
        c.now = 1050;
        // every original nonce is still remembered, so replay is still caught
        for (std::uint64_t n = 1; n <= 3; ++n)
            if (l.consume(n, 1000) != ReplayVerdict::Replay) return false;
        return l.consume(4, 1050) == ReplayVerdict::CapacityExhausted;
    }
    if (s == "recovery_after_expiry") {
        ManualClock c(1000); NonceLedger l(c, policy(2, 100));
        (void)l.consume(1, 1000); (void)l.consume(2, 1000);
        if (l.consume(3, 1000) != ReplayVerdict::CapacityExhausted) return false;
        c.now = 1101;  // originals expired
        return l.consume(3, 1101) == ReplayVerdict::Accepted && l.size() == 1 &&
               l.consume(1, 1000) == ReplayVerdict::Expired;
    }
    if (s == "memory_bound_holds_under_flood") {
        ManualClock c(1000); NonceLedger l(c, policy(64, 100));
        std::size_t accepted = 0;
        for (std::uint64_t n = 1; n <= 10000; ++n)
            if (l.consume(n, 1000) == ReplayVerdict::Accepted) ++accepted;
        return accepted == 64 && l.size() == 64;
    }
    if (s == "invalid_configuration_rejects_everything") {
        ManualClock c(1000);
        const ReplayPolicy bad[] = {policy(0, 100), policy(MaxReplayEntries + 1, 100),
                                    policy(8, 0), policy(8, MaxReplayLifetimeMs + 1)};
        for (const auto& p : bad) {
            NonceLedger l(c, p);
            if (l.valid() || l.consume(1, 1000) != ReplayVerdict::InvalidConfiguration) return false;
        }
        NonceLedger edge(c, policy(MaxReplayEntries, MaxReplayLifetimeMs));
        return edge.valid();
    }
    if (s == "concurrent_same_nonce_accepted_once") {
        ManualClock c(1000); NonceLedger l(c, policy(64, 100));
        std::atomic<int> accepted{0}, replayed{0};
        std::vector<std::thread> ts;
        for (int i = 0; i < 8; ++i)
            ts.emplace_back([&] {
                for (std::uint64_t n = 1; n <= 200; ++n) {
                    const auto v = l.consume(n % 32 + 1, 1000);
                    if (v == ReplayVerdict::Accepted) ++accepted;
                    else if (v == ReplayVerdict::Replay) ++replayed;
                }
            });
        for (auto& t : ts) t.join();
        return accepted == 32 && l.size() == 32 && accepted + replayed == 1600;
    }
    if (s == "concurrent_capacity_exact") {
        ManualClock c(1000); NonceLedger l(c, policy(100, 100));
        std::atomic<int> accepted{0}, full{0};
        std::vector<std::thread> ts;
        for (int i = 0; i < 4; ++i)
            ts.emplace_back([&, i] {
                for (std::uint64_t n = 1; n <= 100; ++n) {
                    const auto v = l.consume(static_cast<std::uint64_t>(i) * 1000 + n, 1000);
                    if (v == ReplayVerdict::Accepted) ++accepted;
                    else if (v == ReplayVerdict::CapacityExhausted) ++full;
                }
            });
        for (auto& t : ts) t.join();
        return accepted == 100 && full == 300 && l.size() == 100;
    }
    if (s == "steady_clock_is_monotonic") {
        SteadyClock sc; const auto a = sc.now_ms(); const auto b = sc.now_ms();
        return b >= a;
    }
    std::cerr << "unknown scenario " << s << '\n';
    return false;
}
} // namespace
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const bool ok = run(argv[1]);
    std::cout << (ok ? "PASS" : "FAIL") << " replay ledger " << argv[1] << '\n';
    return ok ? 0 : 1;
}

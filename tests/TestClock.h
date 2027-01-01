#pragma once
#include <datapacket/MonotonicClock.h>
// Deterministic monotonic clock for tests. Single-threaded writers only.
struct ManualClock final : salix::datapacket::IMonotonicClock {
    explicit ManualClock(std::uint64_t start_ms = 0) : now(start_ms) {}
    std::uint64_t now_ms() const override { return now; }
    std::uint64_t now;
};

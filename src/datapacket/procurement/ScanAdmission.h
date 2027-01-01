#pragma once
#include "Scanner.h"
#include "Ledger.h"
#include "Gate.h"

namespace ap1 {
// One all-or-none attempt. No API accepts an approved row as authority.
class ScanBatch final {
    D manifest_;
    std::uint8_t actor_;
    Journal& journal_;
    Deadline limit_{};
    std::vector<Row> results_;
    bool closed_ = false;
public:
    ScanBatch(const Order&, std::uint8_t actor, Journal&);
    ScanBatch(const ScanBatch&) = delete;
    ScanBatch& operator=(const ScanBatch&) = delete;
    void inspect(const Order&, std::size_t, const Bytes&, const Policy&);
    void consume(const Order&, const Snapshots&, std::uint8_t actor);
    void project(std::vector<Row>&) const;
};
} // namespace ap1

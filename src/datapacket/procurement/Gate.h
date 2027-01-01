#pragma once
#include "Records.h"
#include <functional>

namespace ap1 {
// These inputs belong to the local trusted supervisor, never the manifest.
// check must throw Error("TIMEOUT") on expiry before checking for Stop.
struct Policy {
    bool enabled = false, confirmed = false;
    std::function<void()> check{};
    bool requiredScan = false; // local trusted selection, never inferred from input
    void poll() const;
};

// Private VAF1 picker attestation. digest covers the exact snapshot bytes,
// evidence pins the private picker record including that digest. regular
// includes the fixed-local, no-reparse, single-link checks by the picker.
// No path, machine identity or picker token is sent to the other peer.
struct Origin {
    D digest{};
    bool picker = false, local = false, regular = false;
    bool downloaded = false, restored = false;
    D evidence{};
};

using Snapshots = std::vector<Bytes>;
void requireText(const Bytes&);
// Passive validation is necessary for both policies. It grants no scan authority.
// Required-scan delivery also needs a consumed ScanBatch.
void gate(const Item&, const Bytes&, const Policy&);
void senderGate(const Item&, const Bytes&, const Origin&, const Policy&);
} // namespace ap1

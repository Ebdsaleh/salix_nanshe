#pragma once
#include "Records.h"

namespace ap1 {
// The public key comes from the trusted local provider configuration.
// P-256, big-endian 32-byte fields: X || Y and r || s respectively.
using ScanPublicKey = std::array<std::uint8_t, 64>;
using ScanSignature = std::array<std::uint8_t, 64>;

// This verifies the caller's canonical bytes, not admission or freshness.
bool verifyScanSignature(const ScanPublicKey&, const Bytes& transcript,
                         const ScanSignature&) noexcept;
} // namespace ap1

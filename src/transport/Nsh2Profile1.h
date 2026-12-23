#pragma once
// NSH2 Cancel Profile 1 (portable, simulated Phase B). Design: NSH2-CANCEL-P1-R01 with the R02
// erratum as qualified by DOT NANSHE-NSH2-R02-DOT-PLAYBOOK-B01. This unit is independent of the
// staged FrameProtocolV2 codec: it shares only the 80-byte Final field layout and never calls
// the staged encoder or decoder. It is compiled into tests only (no shipping target), has no
// I/O, no transport and no OS dependency, and is not an endpoint.
#include <core/InferenceWorker.h>
#include <array>
#include <cstdint>

namespace nanshe::transport::nsh2p1 {

// ---- NSH2-QA-001: typed terminal settlement and CancelAck truth ------------------------------

enum class FinalDisposition : std::uint8_t { Emit, CloseWithoutFinal };
struct FinalDecision {
    FinalDisposition disposition = FinalDisposition::CloseWithoutFinal;
    std::array<std::uint8_t, 80> payload{};   // all zero unless disposition == Emit
};

// Encodes the Profile 1 Final for one admitted ticket from the worker's settled Result, or
// decides that no Final may be written (adapter fault). Layout: [0] outcome, [1] stop,
// [2] check, [3] backend; little-endian u32 at 4 prompt, 8 sampled, 12 accepted, 16 emitted,
// 20 context, 24 body_bytes, 28 slices, 32 diagnostic, 36 flags; u64 at 40 turn_id (= ticket);
// SHA-256 of the body at 48..79. Flags: bit 0 cancel recorded, bit 1 history committed, bit 2
// counters unavailable, bit 3 history unknown (bits 2 and 3 only on the normalised engine-
// exception shape); other bits zero. `scripted` permits backend Mock (4), for scripted engines
// in tests only. Fails closed (CloseWithoutFinal) on: ticket 0, a missing recorded flag, origin
// Unknown / WorkerShutdown / UnsupportedLegacy, an origin/shape mismatch, a typed result
// outside the R02 B2 tuple table, a stop outside {1,2,4,5,6,7,8,9,10,11,13}, a body that is not
// canonical UTF-8 or exceeds 16,384 bytes. Pre-admission refusals are not worker results and
// are not produced here.
FinalDecision encode_final(const nanshe::core::InferenceWorker::Result& result, std::uint64_t ticket,
                           bool scripted) noexcept;

// CancelAck (status, phase) legality, R02 B3.4: statuses 1 and 2 pair with phase 1 (Queued) or
// 2 (Running); statuses 3 and 4 pair with phase 3 (Finished); everything else is illegal.
bool cancel_ack_pair_valid(std::uint16_t status, std::uint8_t phase) noexcept;

} // namespace nanshe::transport::nsh2p1

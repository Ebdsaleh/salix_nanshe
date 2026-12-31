#pragma once
// NSH2 Cancel Profile 1 (portable, simulated Phase B). Design: NSH2-CANCEL-P1-R01 with the R02
// erratum as qualified by DOT NANSHE-NSH2-R02-DOT-PLAYBOOK-B01. This unit is independent of the
// staged FrameProtocolV2 codec: it shares only the 80-byte Final field layout and never calls
// the staged encoder or decoder. It is compiled into tests only (no shipping target), has no
// I/O, no transport and no OS dependency, and is not an endpoint.
#include <core/InferenceWorker.h>
#include <array>
#include <cstddef>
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
// in tests only. NSH2-QA-001 binding: the Result must have been settled by exactly the expected
// worker (settled_instance == expected.instance) for exactly the expected ticket (settled_ticket
// == expected.id), both nonzero, before anything is encoded; only then is expected.id written as
// turn_id. Fails closed (CloseWithoutFinal, all-zero payload) on: a zero or mismatched identity,
// ticket 0, a missing recorded flag, origin
// Unknown / WorkerShutdown / UnsupportedLegacy, an origin/shape mismatch, a typed result
// outside the R02 B2 tuple table, a stop outside {1,2,4,5,6,7,8,9,10,11,13}, a body that is not
// canonical UTF-8 or exceeds the negotiated ceiling (default 16,384, maximum 65,536). Pre-admission refusals are not worker results and
// are not produced here.
FinalDecision encode_final(const nanshe::core::InferenceWorker::Result& result,
                           const nanshe::core::InferenceWorker::Ticket& expected, bool scripted,
                           std::size_t negotiated_body = 16384) noexcept;

// CancelAck (status, phase) legality, R02 B3.4: statuses 1 and 2 pair with phase 1 (Queued) or
// 2 (Running); statuses 3 and 4 pair with phase 3 (Finished); everything else is illegal.
bool cancel_ack_pair_valid(std::uint16_t status, std::uint8_t phase) noexcept;

// ---- NSH2-ARCH-002: epoch truth and bounded transcript receipt -------------------------------

// What the client knows about admission of its Prompt. Unknown from the moment a Prompt may
// have been delivered until an Accepted or a refusal settles it.
enum class AdmissionKnowledge : std::uint8_t { NotAdmitted, Unknown, Admitted };
enum class EpochState : std::uint8_t { Known, Uncertain };
struct EpochObservation {
    AdmissionKnowledge admission = AdmissionKnowledge::NotAdmitted;
    bool final_valid = false;      // a validated Final for this exchange is held
    std::uint8_t diagnostic = 0;   // the held Final's diagnostic (9 = HistoryEpochUncertain)
    bool history_unknown = false;  // the held Final reported history unknown (flag bit 3)
};
// Client epoch rule. An Uncertain epoch never returns to Known here (only adopt_fresh_epoch).
EpochState observe_epoch(EpochState current, EpochObservation observation) noexcept;
// The only way out of an Uncertain epoch: an explicit owner/operator reset to a different,
// nonzero server epoch. Never automatic; never a replay.
bool adopt_fresh_epoch(std::array<std::uint8_t, 16> previous, std::array<std::uint8_t, 16> next,
                       bool explicit_owner_reset) noexcept;

// Events of the fake connection adapter (B only). ServerEnd is an explicit, directional end of
// the server transcript supplied by the fake adapter; it is not a protocol frame and not a
// claim about any real pipe or socket.
enum class TranscriptEvent : std::uint8_t { ServerFrame, ServerEnd, Deadline, Disconnect };
struct ReceiptDecision {
    bool keep_final = false;            // the validated Final remains the outcome
    bool ack_eligible = false;          // the client may send its Ack
    bool transport_violation = false;   // the transcript is invalid (reported, never hidden)
};
ReceiptDecision decide_receipt(bool valid_final, bool positive_server_end, bool trailing_bytes,
                               bool within_receipt_window) noexcept;

// ---- NSH2-SEC-002: same-ticket retirement, finite supervision and deadlines ------------------

// Local monotonic milliseconds of one side only (never compared across hosts). kNever means
// "not yet scheduled". Every addition saturates. A deadline is open while now < limit, so an
// event exactly at the limit is late.
struct TurnDeadlines {
    static constexpr std::uint64_t kNever = ~std::uint64_t{0};
    std::uint64_t hello = kNever, prompt = kNever, accepted = kNever, turn = kNever, settlement = kNever,
                  delivery = kNever, receipt = kNever;
    // T0 (connect accepted): hello = T0 + 5 s, prompt = T0 + 10 s, receipt cap = T0 + 265 s.
    static TurnDeadlines at_connect(std::uint64_t t0) noexcept;
    // Tprompt (complete Prompt, already checked open against `prompt`): accepted =
    // min(Tprompt + 5 s, Tprompt + 240 s), turn = Tprompt + 240 s, delivery cap = Tprompt +
    // 250 s, settlement = turn + 10 s (the turn deadline is itself a settlement trigger).
    void prompt_complete(std::uint64_t t_prompt) noexcept;
    // A Cancel processed or the connection lost at `t`: settlement = min(settlement, t + 10 s).
    // The first trigger wins; a later trigger never extends or resets it.
    void settlement_trigger(std::uint64_t t) noexcept;
    void sealed(std::uint64_t t_seal) noexcept;        // delivery = min(delivery, Tseal + 10 s)
    void final_written(std::uint64_t t_final) noexcept; // receipt = min(receipt, Tfinal + 5 s)
};
bool deadline_open(std::uint64_t now, std::uint64_t limit) noexcept;

// Reuse of the model lease and of the (fake) connection slot for the next admission.
enum class ReuseState : std::uint8_t { Held, Available, Quarantined, Unavailable };
ReuseState next_reuse(bool settled, bool worker_retired, bool history_known, bool quarantined,
                      bool transport_retired) noexcept;

} // namespace nanshe::transport::nsh2p1

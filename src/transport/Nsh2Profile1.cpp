#include <transport/Nsh2Profile1.h>
#include <core/GenerationOutcome.h>
#include <datapacket/Sha256.h>
#include <cstring>

namespace nanshe::transport::nsh2p1 {
namespace {
using nanshe::core::GenerationResult;
using nanshe::core::StopReason;
using nanshe::core::StructureCheck;
using nanshe::core::TurnOutcome;
using Worker = nanshe::core::InferenceWorker;

constexpr std::uint32_t kCancelRecorded = 1u << 0;
constexpr std::uint32_t kHistoryCommitted = 1u << 1;
constexpr std::uint32_t kCountersUnavailable = 1u << 2;
constexpr std::uint32_t kHistoryUnknown = 1u << 3;
constexpr std::size_t kMaxBody = 65536;

struct Fields {
    std::uint8_t outcome = 0, stop = 0, check = 0, backend = 0;
    std::uint32_t prompt = 0, sampled = 0, accepted = 0, emitted = 0, context = 0, body_bytes = 0, slices = 0;
    std::uint32_t diagnostic = 0, flags = 0;
    std::uint64_t turn = 0;
    const std::string* body = nullptr;
};

void put32(std::uint8_t* p, std::uint32_t v) noexcept {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}
void put64(std::uint8_t* p, std::uint64_t v) noexcept {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}

FinalDecision emit(const Fields& f) noexcept {
    FinalDecision d;
    auto& o = d.payload;
    o[0] = f.outcome; o[1] = f.stop; o[2] = f.check; o[3] = f.backend;
    const std::uint32_t v[9] = {f.prompt, f.sampled, f.accepted, f.emitted, f.context, f.body_bytes, f.slices,
                                f.diagnostic, f.flags};
    for (std::size_t i = 0; i < 9; ++i) put32(&o[4 + 4 * i], v[i]);
    put64(&o[40], f.turn);
    const std::string empty;
    const std::string& body = f.body ? *f.body : empty;
    const auto digest = salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(body.data()), body.size());
    std::memcpy(&o[48], digest.data(), digest.size());
    d.disposition = FinalDisposition::Emit;
    return d;
}

FinalDecision close() noexcept { return {}; }

bool stop_in_domain(StopReason s) noexcept {
    switch (s) {
    case StopReason::ModelEog: case StopReason::ConfiguredStop: case StopReason::TotalTokens:
    case StopReason::Context: case StopReason::OutputBytes: case StopReason::Deadline:
    case StopReason::Cancelled: case StopReason::ResourcePressure: case StopReason::DecodeError:
    case StopReason::InvalidOutput: case StopReason::AdmissionRefused:
        return true;
    default:
        return false;   // None, StepBudget, UnknownLegacy (and unknown values) are never encoded
    }
}

bool normal_stop(StopReason s) noexcept { return s == StopReason::ModelEog || s == StopReason::ConfiguredStop; }

// The R02 B2.2 tuple table for a typed engine result (after the core invariants).
bool typed_tuple_legal(const GenerationResult& g, bool recorded) noexcept {
    const auto& c = g.counters;
    const bool body = !g.body.empty();
    const unsigned diag = static_cast<unsigned>(g.diagnostic);
    if (diag > 8) return false;
    switch (g.outcome) {
    case TurnOutcome::Completed:
        return normal_stop(g.stop) && (g.check == StructureCheck::NotApplicable || g.check == StructureCheck::Passed) &&
               body && c.emitted >= 1 && diag == 0;
    case TurnOutcome::Partial:
        if (!body || c.emitted < 1) return false;
        if (normal_stop(g.stop))
            return g.check == StructureCheck::NotRun || g.check == StructureCheck::Incomplete || g.check == StructureCheck::Invalid;
        return g.stop == StopReason::TotalTokens || g.stop == StopReason::Context || g.stop == StopReason::OutputBytes ||
               g.stop == StopReason::Deadline || g.stop == StopReason::ResourcePressure || g.stop == StopReason::DecodeError;
    case TurnOutcome::Failed:
        return !body && !g.history_committed &&
               (normal_stop(g.stop) || g.stop == StopReason::TotalTokens || g.stop == StopReason::Context ||
                g.stop == StopReason::OutputBytes || g.stop == StopReason::Deadline ||
                g.stop == StopReason::ResourcePressure || g.stop == StopReason::DecodeError ||
                g.stop == StopReason::InvalidOutput);
    case TurnOutcome::Cancelled:
        return g.stop == StopReason::Cancelled && recorded && !g.history_committed && diag == 0 &&
               (body || g.check == StructureCheck::NotRun);
    case TurnOutcome::Refused:
        return g.stop == StopReason::AdmissionRefused && !body && !c.sampled && !c.accepted && !c.emitted && !c.slices &&
               diag >= 1 && !g.history_committed;
    }
    return false;
}

// The worker's legacy code must agree with the typed outcome (a mismatch is a wrong shape).
bool legacy_code_consistent(const Worker::Result& r) noexcept {
    switch (r.typed.outcome) {
    case TurnOutcome::Completed: case TurnOutcome::Partial:
        return r.code == Worker::ResultCode::Completed && r.text == r.typed.body;
    case TurnOutcome::Cancelled:
        return r.code == Worker::ResultCode::Cancelled;
    case TurnOutcome::Refused: case TurnOutcome::Failed:
        return r.code == Worker::ResultCode::Failed;
    }
    return false;
}

FinalDecision encode_typed(const Worker::Result& r, std::uint64_t ticket, bool scripted, bool recorded, std::size_t limit) {
    if (!r.has_typed || !legacy_code_consistent(r)) return close();
    const GenerationResult& g = r.typed;
    if (!nanshe::core::result_invariants_hold(g)) return close();
    if (!stop_in_domain(g.stop)) return close();
    const unsigned check = static_cast<unsigned>(g.check), backend = static_cast<unsigned>(g.backend);
    if (check < 1 || check > 5) return close();
    if (backend < 1 || backend > 4 || (backend == 4 && !scripted)) return close();
    if (!limit || limit > kMaxBody || g.body.size() > limit || !nanshe::core::valid_utf8(g.body)) return close();
    if (!typed_tuple_legal(g, recorded)) return close();
    Fields f;
    f.outcome = static_cast<std::uint8_t>(g.outcome);
    f.stop = static_cast<std::uint8_t>(g.stop);
    f.check = static_cast<std::uint8_t>(check);
    f.backend = static_cast<std::uint8_t>(backend);
    f.prompt = g.counters.prompt_tokens;
    f.sampled = g.counters.sampled;
    f.accepted = g.counters.accepted;
    f.emitted = g.counters.emitted;
    f.context = g.counters.context_tokens;
    f.body_bytes = static_cast<std::uint32_t>(g.body.size());
    f.slices = g.counters.slices;
    f.diagnostic = static_cast<std::uint32_t>(g.diagnostic);
    f.flags = (recorded ? kCancelRecorded : 0u) | (g.history_committed ? kHistoryCommitted : 0u);
    f.turn = ticket;
    f.body = &g.body;
    return emit(f);
}
} // namespace

FinalDecision encode_final(const Worker::Result& r, const Worker::Ticket& expected, bool scripted, std::size_t negotiated_body) noexcept {
    try {
        // NSH2-QA-001: bind before any digest or encoding. A Result settled by another worker or
        // for another ticket (or by no worker at all) never becomes this ticket's Final, and no
        // final cache or status() lookup is consulted. expected.id is used only after equality.
        if (expected.instance == 0 || expected.id == 0 || r.settled_instance != expected.instance ||
            r.settled_ticket != expected.id)
            return close();
        const std::uint64_t ticket = expected.id;
        if (ticket == 0 || !r.cancel_recorded.has_value()) return close();
        const bool recorded = *r.cancel_recorded;
        using Origin = Worker::SettlementOrigin;
        switch (r.origin) {
        case Origin::TypedEngine:
            return encode_typed(r, ticket, scripted, recorded, negotiated_body);
        case Origin::CancelledBeforeEngine: {
            // Normalised pre-engine Cancelled: zero counters are actual (the engine never ran).
            if (r.code != Worker::ResultCode::Cancelled || r.has_typed || !r.text.empty() || !recorded) return close();
            Fields f;
            f.outcome = static_cast<std::uint8_t>(TurnOutcome::Cancelled);
            f.stop = static_cast<std::uint8_t>(StopReason::Cancelled);
            f.check = static_cast<std::uint8_t>(StructureCheck::NotRun);
            f.backend = 3;   // Unverified: no engine observation exists
            f.flags = kCancelRecorded;
            f.turn = ticket;
            return emit(f);
        }
        case Origin::EngineException: {
            // Normalised engine exception: counters are unavailable (not measured zero work) and
            // history is unknown (the engine may have changed it before throwing).
            if (r.code != Worker::ResultCode::Failed || r.has_typed || !r.text.empty()) return close();
            Fields f;
            f.outcome = static_cast<std::uint8_t>(TurnOutcome::Failed);
            f.stop = static_cast<std::uint8_t>(StopReason::DecodeError);
            f.check = static_cast<std::uint8_t>(StructureCheck::NotRun);
            f.backend = 3;
            f.flags = kCountersUnavailable | kHistoryUnknown | (recorded ? kCancelRecorded : 0u);
            f.turn = ticket;
            return emit(f);
        }
        case Origin::Unknown:
        case Origin::WorkerShutdown:
        case Origin::UnsupportedLegacy:
            return close();
        }
        return close();
    } catch (...) {
        return close();
    }
}

bool cancel_ack_pair_valid(std::uint16_t status, std::uint8_t phase) noexcept {
    if (status == 1 || status == 2) return phase == 1 || phase == 2;
    if (status == 3 || status == 4) return phase == 3;
    return false;
}

// The epoch becomes Uncertain on: a diagnostic-9 refusal (even after an earlier verified Final
// whose Ack was lost), a history-unknown Final, or loss of the response while admission is not
// disproven (Unknown counts: a Prompt that may have been delivered can have been admitted).
EpochState observe_epoch(EpochState current, EpochObservation o) noexcept {
    if (current == EpochState::Uncertain) return EpochState::Uncertain;
    if (o.diagnostic == 9) return EpochState::Uncertain;
    if (o.history_unknown) return EpochState::Uncertain;
    if (!o.final_valid && o.admission != AdmissionKnowledge::NotAdmitted) return EpochState::Uncertain;
    return EpochState::Known;
}

bool adopt_fresh_epoch(std::array<std::uint8_t, 16> previous, std::array<std::uint8_t, 16> next,
                       bool explicit_owner_reset) noexcept {
    bool nonzero = false;
    for (auto b : next) if (b) nonzero = true;
    return explicit_owner_reset && nonzero && next != previous;
}

// A validated Final is always kept. The Ack is permitted only after the adapter's explicit
// positive end of the server transcript, inside the receipt window, with no bytes after the
// Final; any such bytes (before or after the end) make the transcript a reported violation.
ReceiptDecision decide_receipt(bool valid_final, bool positive_server_end, bool trailing_bytes,
                               bool within_receipt_window) noexcept {
    ReceiptDecision d;
    d.keep_final = valid_final;
    d.transport_violation = trailing_bytes;
    d.ack_eligible = valid_final && positive_server_end && !trailing_bytes && within_receipt_window;
    return d;
}

namespace {
std::uint64_t sat_add(std::uint64_t a, std::uint64_t b) noexcept {
    return a > TurnDeadlines::kNever - b ? TurnDeadlines::kNever : a + b;
}
std::uint64_t min64(std::uint64_t a, std::uint64_t b) noexcept { return a < b ? a : b; }
} // namespace

TurnDeadlines TurnDeadlines::at_connect(std::uint64_t t0) noexcept {
    TurnDeadlines d;
    d.hello = sat_add(t0, 5000);
    d.prompt = sat_add(t0, 10000);
    d.receipt = sat_add(t0, 265000);
    return d;
}
void TurnDeadlines::prompt_complete(std::uint64_t t_prompt) noexcept {
    turn = sat_add(t_prompt, 240000);
    accepted = min64(sat_add(t_prompt, 5000), turn);
    delivery = sat_add(t_prompt, 250000);
    settlement = min64(settlement, sat_add(turn, 10000));
}
void TurnDeadlines::settlement_trigger(std::uint64_t t) noexcept { settlement = min64(settlement, sat_add(t, 10000)); }
void TurnDeadlines::sealed(std::uint64_t t_seal) noexcept { delivery = min64(delivery, sat_add(t_seal, 10000)); }
void TurnDeadlines::final_written(std::uint64_t t_final) noexcept { receipt = min64(receipt, sat_add(t_final, 5000)); }

bool deadline_open(std::uint64_t now, std::uint64_t limit) noexcept { return now < limit; }

// Quarantine dominates (transport retirement never clears it); unknown history makes the lease
// Unavailable until an explicit fresh epoch; otherwise the lease is Held until the ticket is
// both settled and positively retired by the worker, and the connection slot is Held until the
// transport has retired. Readiness of the future alone never makes anything Available.
ReuseState next_reuse(bool settled, bool worker_retired, bool history_known, bool quarantined,
                      bool transport_retired) noexcept {
    if (quarantined) return ReuseState::Quarantined;
    if (!history_known) return ReuseState::Unavailable;
    if (!settled || !worker_retired) return ReuseState::Held;
    if (!transport_retired) return ReuseState::Held;
    return ReuseState::Available;
}

} // namespace nanshe::transport::nsh2p1

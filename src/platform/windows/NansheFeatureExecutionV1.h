// Windows-only NSH1 feature_execution v1 diagnostic helper.
// Opt-in, body-free, bounded stderr record. Does not change NSH1 wire, stdout,
// compose_v1_reply, or the existing nsh1-completion v=1 line.
#ifndef SALIX_NANSHE_FEATURE_EXECUTION_V1_H
#define SALIX_NANSHE_FEATURE_EXECUTION_V1_H

#ifndef _WIN32
#error NansheFeatureExecutionV1 is Windows-only.
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <core/GenerationOutcome.h>
#include <core/InferencePlanner.h>
#include <core/InferenceWorker.h>
#include <datapacket/Sha256.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace nanshe::platform::windows::fe_v1 {

inline constexpr std::size_t kMaxRecordBytes = 1536;
inline constexpr std::size_t kBodyHardLimit = 65536;
inline constexpr std::size_t kPayloadStoreCap = 16384;
inline constexpr std::uint64_t kPipeClientMs = 240000;
inline constexpr const char* kPrefix = "[Nanshe] feature_execution";

enum class Origin : std::uint8_t {
    TypedEngine,
    CancelledBeforeEngine,
    EngineException,
    WorkerShutdown,
    UnsupportedLegacy,
    FutureException,
    InvalidSettlement,
    Unknown
};
enum class ResultKind : std::uint8_t { Typed, Untyped, None };
enum class Composition : std::uint8_t { Frame, Error };
enum class MeterKind : std::uint8_t { Unknown, Measured };

struct Meter {
    MeterKind kind = MeterKind::Unknown;
    std::uint32_t value = 0;
};

struct ProcessSnapshot {
    bool enabled = false;
    std::uint32_t pid = 0;
    std::uint64_t process_start_100ns = 0;
    bool pid_known = false;
    bool start_known = false;
    char source_commit[41]{};
    char source_reason[32]{};
};

struct Record {
    char bytes[kMaxRecordBytes]{};
    std::uint16_t length = 0;
};

struct EventFacts {
    ProcessSnapshot process{};
    std::uint64_t worker_instance = 0;
    std::uint64_t ticket = 0;
    std::uint64_t seq = 0;
    Origin origin = Origin::Unknown;
    ResultKind result_kind = ResultKind::None;
    bool typed_bound = false;
    nanshe::core::TurnOutcome outcome = nanshe::core::TurnOutcome::Failed;
    nanshe::core::StopReason stop = nanshe::core::StopReason::UnknownLegacy;
    nanshe::core::StructureCheck check = nanshe::core::StructureCheck::NotRun;
    nanshe::core::BackendKind backend = nanshe::core::BackendKind::Unverified;
    bool outcome_known = false;
    bool stop_known = false;
    bool check_known = false;
    bool backend_known = false;
    std::optional<bool> cancel_recorded{};
    std::optional<bool> history_committed{};
    std::optional<nanshe::core::TaskIntent> intent{};
    bool adaptive = true;
    std::uint64_t client_max_body_bytes = 0;
    nanshe::core::GenerationCounters counters{};
    bool counters_present = false;
    Composition composition = Composition::Error;
    std::optional<bool> marked{};
    std::string_view body{};
    std::string_view payload{};
    bool hash_body = false;
    bool hash_payload = false;
};

using SinkFn = bool (*)(void* context, std::string_view line) noexcept;

struct SinkHook {
    SinkFn fn = nullptr;
    void* context = nullptr;
    int attempts = 0;
};

inline SinkHook& test_sink() noexcept {
    static SinkHook hook;
    return hook;
}

inline bool ascii_hex40(std::string_view text) noexcept {
    if (text.size() != 40) return false;
    for (const unsigned char ch : text) {
        const bool digit = ch >= '0' && ch <= '9';
        const bool lower = ch >= 'a' && ch <= 'f';
        if (!digit && !lower) return false;
    }
    return true;
}

inline bool known_unknown_reason(std::string_view reason) noexcept {
    return reason == "not-configured" || reason == "git-missing" || reason == "git-timeout" ||
           reason == "git-failed" || reason == "not-a-repository" || reason == "wrong-root" ||
           reason == "bad-head" || reason == "dirty" || reason == "unknown";
}

inline void copy_stamp(char* dest, std::size_t dest_size, std::string_view text) noexcept {
    if (dest_size == 0) return;
    const std::size_t n = text.size() < dest_size - 1 ? text.size() : dest_size - 1;
    if (n != 0) std::memcpy(dest, text.data(), n);
    dest[n] = '\0';
}

inline ProcessSnapshot capture_snapshot(std::string_view commit, std::string_view reason) noexcept {
    ProcessSnapshot snap;
    wchar_t value[8]{};
    const DWORD count = GetEnvironmentVariableW(L"NANSHE_FEATURE_EXECUTION", value, 8);
    snap.enabled = count == 1 && value[0] == L'1';
    const DWORD pid = GetCurrentProcessId();
    if (pid != 0) {
        snap.pid = static_cast<std::uint32_t>(pid);
        snap.pid_known = true;
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        ULARGE_INTEGER joined{};
        joined.LowPart = created.dwLowDateTime;
        joined.HighPart = created.dwHighDateTime;
        if (joined.QuadPart != 0) {
            snap.process_start_100ns = joined.QuadPart;
            snap.start_known = true;
        }
    }
    const bool clean = reason == "clean" && ascii_hex40(commit);
    const bool unknown_pair = commit == "unknown" && known_unknown_reason(reason);
    if (clean) {
        copy_stamp(snap.source_commit, sizeof(snap.source_commit), commit);
        copy_stamp(snap.source_reason, sizeof(snap.source_reason), reason);
    } else if (unknown_pair) {
        copy_stamp(snap.source_commit, sizeof(snap.source_commit), "unknown");
        copy_stamp(snap.source_reason, sizeof(snap.source_reason), reason);
    } else {
        copy_stamp(snap.source_commit, sizeof(snap.source_commit), "unknown");
        copy_stamp(snap.source_reason, sizeof(snap.source_reason), "unknown");
    }
    return snap;
}

inline const char* origin_name(Origin origin) noexcept {
    switch (origin) {
    case Origin::TypedEngine: return "typed-engine";
    case Origin::CancelledBeforeEngine: return "cancelled-before-engine";
    case Origin::EngineException: return "engine-exception";
    case Origin::WorkerShutdown: return "worker-shutdown";
    case Origin::UnsupportedLegacy: return "unsupported-legacy";
    case Origin::FutureException: return "future-exception";
    case Origin::InvalidSettlement: return "invalid-settlement";
    case Origin::Unknown: return "unknown";
    }
    return "unknown";
}

inline Origin map_origin(nanshe::core::InferenceWorker::SettlementOrigin origin) noexcept {
    using SettlementOrigin = nanshe::core::InferenceWorker::SettlementOrigin;
    switch (origin) {
    case SettlementOrigin::TypedEngine: return Origin::TypedEngine;
    case SettlementOrigin::CancelledBeforeEngine: return Origin::CancelledBeforeEngine;
    case SettlementOrigin::EngineException: return Origin::EngineException;
    case SettlementOrigin::WorkerShutdown: return Origin::WorkerShutdown;
    case SettlementOrigin::UnsupportedLegacy: return Origin::UnsupportedLegacy;
    case SettlementOrigin::Unknown: return Origin::Unknown;
    }
    return Origin::Unknown;
}

inline const char* outcome_text(nanshe::core::TurnOutcome outcome) noexcept {
    switch (outcome) {
    case nanshe::core::TurnOutcome::Completed: return "completed";
    case nanshe::core::TurnOutcome::Partial: return "partial";
    case nanshe::core::TurnOutcome::Refused: return "refused";
    case nanshe::core::TurnOutcome::Failed: return "failed";
    case nanshe::core::TurnOutcome::Cancelled: return "cancelled";
    }
    return "unknown";
}

inline const char* stop_text(nanshe::core::StopReason stop) noexcept {
    switch (stop) {
    case nanshe::core::StopReason::ModelEog: return "model-eog";
    case nanshe::core::StopReason::ConfiguredStop: return "configured-stop";
    case nanshe::core::StopReason::TotalTokens: return "total-tokens";
    case nanshe::core::StopReason::Context: return "context";
    case nanshe::core::StopReason::OutputBytes: return "output-bytes";
    case nanshe::core::StopReason::Deadline: return "deadline";
    case nanshe::core::StopReason::Cancelled: return "cancelled";
    case nanshe::core::StopReason::ResourcePressure: return "resource-pressure";
    case nanshe::core::StopReason::DecodeError: return "decode-error";
    case nanshe::core::StopReason::InvalidOutput: return "invalid-output";
    case nanshe::core::StopReason::UnknownLegacy: return "unknown-legacy";
    case nanshe::core::StopReason::AdmissionRefused: return "admission-refused";
    case nanshe::core::StopReason::None:
    case nanshe::core::StopReason::StepBudget:
        return "unknown";
    }
    return "unknown";
}

inline const char* check_text(nanshe::core::StructureCheck check) noexcept {
    switch (check) {
    case nanshe::core::StructureCheck::NotApplicable: return "not-applicable";
    case nanshe::core::StructureCheck::NotRun: return "not-run";
    case nanshe::core::StructureCheck::Passed: return "lexical-passed";
    case nanshe::core::StructureCheck::Incomplete: return "incomplete";
    case nanshe::core::StructureCheck::Invalid: return "invalid";
    }
    return "unknown";
}

inline const char* backend_text(nanshe::core::BackendKind backend) noexcept {
    switch (backend) {
    case nanshe::core::BackendKind::Cpu: return "cpu";
    case nanshe::core::BackendKind::VerifiedCuda: return "verified-cuda-offload";
    case nanshe::core::BackendKind::Unverified: return "unverified";
    case nanshe::core::BackendKind::Mock: return "mock";
    }
    return "unknown";
}

inline const char* intent_text(nanshe::core::TaskIntent intent) noexcept {
    switch (intent) {
    case nanshe::core::TaskIntent::QuickChat: return "quick-chat";
    case nanshe::core::TaskIntent::Explain: return "explain";
    case nanshe::core::TaskIntent::Code: return "code";
    case nanshe::core::TaskIntent::Analysis: return "analysis";
    case nanshe::core::TaskIntent::Research: return "research";
    }
    return "unknown";
}

inline bool known_intent(nanshe::core::TaskIntent intent) noexcept {
    switch (intent) {
    case nanshe::core::TaskIntent::QuickChat:
    case nanshe::core::TaskIntent::Explain:
    case nanshe::core::TaskIntent::Code:
    case nanshe::core::TaskIntent::Analysis:
    case nanshe::core::TaskIntent::Research:
        return true;
    }
    return false;
}

struct Writer {
    char* out = nullptr;
    std::size_t used = 0;
    bool ok = true;
    bool put(char ch) noexcept {
        if (!ok || used >= kMaxRecordBytes) { ok = false; return false; }
        out[used++] = ch;
        return true;
    }
    bool append(std::string_view text) noexcept {
        for (const char ch : text) {
            const unsigned char u = static_cast<unsigned char>(ch);
            if (u < 0x20 || u > 0x7e) { ok = false; return false; }
            if (!put(ch)) return false;
        }
        return true;
    }
    bool key(std::string_view name) noexcept {
        return put(' ') && append(name) && put('=');
    }
    bool u64(std::uint64_t value) noexcept {
        char buf[32]{};
        const auto conv = std::to_chars(buf, buf + sizeof(buf), value);
        if (conv.ec != std::errc{}) { ok = false; return false; }
        return append(std::string_view(buf, static_cast<std::size_t>(conv.ptr - buf)));
    }
    bool meter(const Meter& meter_value) noexcept {
        if (meter_value.kind != MeterKind::Measured) return append("unknown");
        return append("measured:") && u64(meter_value.value);
    }
};

inline bool hash_hex(std::string_view bytes, char out[65]) noexcept {
    const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.empty() ? "" : bytes.data());
    const auto digest = salix::datapacket::sha256(data, bytes.size());
    static constexpr char hex[] = "0123456789abcdef";
    for (std::size_t i = 0; i < digest.size(); ++i) {
        out[i * 2] = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 15];
    }
    out[64] = '\0';
    return true;
}

inline bool generation_witness(const EventFacts& facts) noexcept {
    if (!facts.typed_bound || facts.counters.slices == 0) return false;
    if (facts.counters.prompt_tokens == 0 || facts.counters.context_tokens == 0) return false;
    if (facts.counters.prompt_tokens > facts.counters.context_tokens) return false;
    if (facts.counters.emitted > facts.counters.accepted) return false;
    if (facts.counters.accepted > facts.counters.sampled) return false;
    return true;
}

inline bool malformed_generation(const EventFacts& facts) noexcept {
    if (!facts.typed_bound || facts.counters.slices == 0) return false;
    return !generation_witness(facts);
}

inline Meter measured_or_unknown(bool known, std::uint32_t value) noexcept {
    Meter meter;
    if (!known) return meter;
    meter.kind = MeterKind::Measured;
    meter.value = value;
    return meter;
}

inline std::optional<Record> make_record(const EventFacts& facts) noexcept {
    if (!facts.process.enabled) return std::nullopt;
    if (facts.worker_instance == 0 || facts.ticket == 0 || facts.seq == 0) return std::nullopt;
    Record record;
    Writer w{record.bytes, 0, true};
    if (!w.append(kPrefix) || !w.key("v") || !w.append("1")) return std::nullopt;
    if (!w.key("source_commit") || !w.append(facts.process.source_commit)) return std::nullopt;
    if (!w.key("source_reason") || !w.append(facts.process.source_reason)) return std::nullopt;
    if (!w.key("pid")) return std::nullopt;
    if (facts.process.pid_known) { if (!w.u64(facts.process.pid)) return std::nullopt; }
    else if (!w.append("unknown")) return std::nullopt;
    if (!w.key("process_start_100ns")) return std::nullopt;
    if (facts.process.start_known) { if (!w.u64(facts.process.process_start_100ns)) return std::nullopt; }
    else if (!w.append("unknown")) return std::nullopt;
    if (!w.key("worker_instance") || !w.u64(facts.worker_instance)) return std::nullopt;
    if (!w.key("ticket") || !w.u64(facts.ticket)) return std::nullopt;
    if (!w.key("seq") || !w.u64(facts.seq)) return std::nullopt;
    if (!w.key("origin") || !w.append(origin_name(facts.origin))) return std::nullopt;
    const char* kind = facts.result_kind == ResultKind::Typed ? "typed"
                     : facts.result_kind == ResultKind::Untyped ? "untyped" : "none";
    if (!w.key("result_kind") || !w.append(kind)) return std::nullopt;
    if (!w.key("outcome") || !w.append(facts.outcome_known ? outcome_text(facts.outcome) : "unknown"))
        return std::nullopt;
    if (!w.key("stop") || !w.append(facts.stop_known ? stop_text(facts.stop) : "unknown"))
        return std::nullopt;
    if (!w.key("check") || !w.append(facts.check_known ? check_text(facts.check) : "unknown"))
        return std::nullopt;
    if (!w.key("backend") || !w.append(facts.backend_known ? backend_text(facts.backend) : "unknown"))
        return std::nullopt;
    if (!w.key("cancel_recorded")) return std::nullopt;
    if (!facts.cancel_recorded.has_value()) { if (!w.append("unknown")) return std::nullopt; }
    else if (!w.append(*facts.cancel_recorded ? "1" : "0")) return std::nullopt;
    if (!w.key("history_committed")) return std::nullopt;
    if (!facts.history_committed.has_value()) { if (!w.append("unknown")) return std::nullopt; }
    else if (!w.append(*facts.history_committed ? "1" : "0")) return std::nullopt;
    if (!w.key("intent") || !w.append(facts.intent && known_intent(*facts.intent) ? intent_text(*facts.intent) : "unknown"))
        return std::nullopt;
    if (!w.key("budget") || !w.append(facts.adaptive ? "adaptive" : "legacy")) return std::nullopt;

    const bool intent_ok = facts.intent && known_intent(*facts.intent);
    if (!w.key("candidate_total_tokens")) return std::nullopt;
    if (!facts.adaptive) { if (!w.append("128")) return std::nullopt; }
    else if (intent_ok) {
        if (!w.u64(nanshe::core::candidate_grant(*facts.intent).total_tokens)) return std::nullopt;
    } else if (!w.append("unknown")) return std::nullopt;
    if (!w.key("candidate_deadline_ms")) return std::nullopt;
    if (!facts.adaptive) { if (!w.append("none")) return std::nullopt; }
    else if (intent_ok) {
        if (!w.u64(nanshe::core::candidate_grant(*facts.intent).deadline_ms)) return std::nullopt;
    } else if (!w.append("unknown")) return std::nullopt;
    if (!w.key("pipe_client_ms") || !w.u64(kPipeClientMs)) return std::nullopt;
    if (!w.key("client_body_cap")) return std::nullopt;
    if (facts.client_max_body_bytes == 0 || facts.client_max_body_bytes > kPayloadStoreCap) {
        if (!w.append("unknown")) return std::nullopt;
    } else if (!w.u64(facts.client_max_body_bytes)) return std::nullopt;
    if (!w.key("store_cap") || !w.u64(kPayloadStoreCap)) return std::nullopt;
    if (!w.key("applied_total_tokens") || !w.append("unknown")) return std::nullopt;
    if (!w.key("applied_deadline_ms") || !w.append("unknown")) return std::nullopt;
    if (!w.key("applied_body_cap") || !w.append("unknown")) return std::nullopt;

    const bool cancelled_before = facts.origin == Origin::CancelledBeforeEngine &&
                                  facts.result_kind != ResultKind::None;
    const bool witness = generation_witness(facts);
    const bool malformed = malformed_generation(facts);
    const bool input_known = facts.typed_bound && facts.counters_present &&
                             facts.counters.prompt_tokens > 0 && facts.counters.context_tokens > 0 &&
                             facts.counters.prompt_tokens <= facts.counters.context_tokens && !malformed;
    Meter input = measured_or_unknown(input_known, facts.counters.prompt_tokens);
    Meter prefill = measured_or_unknown(witness, facts.counters.prompt_tokens);
    Meter sampled;
    Meter accepted;
    Meter emitted;
    Meter context;
    Meter slices;
    if (cancelled_before) {
        sampled = measured_or_unknown(true, 0);
        accepted = measured_or_unknown(true, 0);
        emitted = measured_or_unknown(true, 0);
    } else if (witness) {
        sampled = measured_or_unknown(true, facts.counters.sampled);
        accepted = measured_or_unknown(true, facts.counters.accepted);
        emitted = measured_or_unknown(true, facts.counters.emitted);
        context = measured_or_unknown(true, facts.counters.context_tokens);
        slices = measured_or_unknown(true, facts.counters.slices);
    }
    if (!w.key("input_tokens") || !w.meter(input)) return std::nullopt;
    if (!w.key("prefill_tokens") || !w.meter(prefill)) return std::nullopt;
    if (!w.key("sampled") || !w.meter(sampled)) return std::nullopt;
    if (!w.key("accepted") || !w.meter(accepted)) return std::nullopt;
    if (!w.key("emitted") || !w.meter(emitted)) return std::nullopt;
    if (!w.key("context_tokens") || !w.meter(context)) return std::nullopt;
    if (!w.key("slices") || !w.meter(slices)) return std::nullopt;
    if (!w.key("bicp_est_tokens") || !w.append("unknown")) return std::nullopt;
    if (!w.key("composition") || !w.append(facts.composition == Composition::Frame ? "frame" : "error"))
        return std::nullopt;
    if (!w.key("marked")) return std::nullopt;
    if (!facts.marked.has_value()) { if (!w.append("unknown")) return std::nullopt; }
    else if (!w.append(*facts.marked ? "1" : "0")) return std::nullopt;

    const bool body_ok = facts.hash_body && facts.body.size() <= kBodyHardLimit &&
                         nanshe::core::valid_utf8(facts.body);
    const bool payload_ok = facts.hash_payload && facts.payload.size() <= kPayloadStoreCap &&
                            nanshe::core::valid_utf8(facts.payload);
    char body_hex[65]{};
    char payload_hex[65]{};
    if (body_ok) hash_hex(facts.body, body_hex);
    if (payload_ok) hash_hex(facts.payload, payload_hex);
    if (!w.key("body_bytes")) return std::nullopt;
    if (body_ok) { if (!w.u64(facts.body.size())) return std::nullopt; }
    else if (!w.append("unknown")) return std::nullopt;
    if (!w.key("body_sha256") || !w.append(body_ok ? body_hex : "unknown")) return std::nullopt;
    if (!w.key("payload_bytes")) return std::nullopt;
    if (payload_ok) { if (!w.u64(facts.payload.size())) return std::nullopt; }
    else if (!w.append("unknown")) return std::nullopt;
    if (!w.key("payload_sha256") || !w.append(payload_ok ? payload_hex : "unknown")) return std::nullopt;
    if (!w.key("transport_receipt") || !w.append("unknown")) return std::nullopt;
    if (!w.ok || w.used == 0 || w.used > kMaxRecordBytes) return std::nullopt;
    record.length = static_cast<std::uint16_t>(w.used);
    return record;
}

inline EventFacts bind_ticket(const ProcessSnapshot& process,
                              const nanshe::core::InferenceWorker::Ticket& ticket,
                              std::uint64_t seq,
                              const nanshe::core::InferenceWorker::SubmitOptions& options) noexcept {
    EventFacts facts;
    facts.process = process;
    facts.worker_instance = ticket.instance;
    facts.ticket = ticket.id;
    facts.seq = seq;
    facts.adaptive = options.adaptive;
    facts.intent = options.intent;
    facts.client_max_body_bytes = options.client_max_body_bytes;
    return facts;
}

inline void apply_future_exception(EventFacts& facts) noexcept {
    facts.origin = Origin::FutureException;
    facts.result_kind = ResultKind::None;
    facts.typed_bound = false;
    facts.outcome_known = false;
    facts.stop_known = false;
    facts.check_known = false;
    facts.backend_known = false;
    facts.cancel_recorded.reset();
    facts.history_committed.reset();
    facts.counters_present = false;
}

inline void apply_bound_result(EventFacts& facts,
                               const nanshe::core::InferenceWorker::Ticket& ticket,
                               const nanshe::core::InferenceWorker::Result& result) noexcept {
    const bool identity_ok = result.settled_instance != 0 && result.settled_ticket != 0 &&
                             result.settled_instance == ticket.instance &&
                             result.settled_ticket == ticket.id;
    if (!identity_ok) {
        facts.origin = Origin::InvalidSettlement;
        facts.result_kind = ResultKind::None;
        facts.typed_bound = false;
        facts.outcome_known = false;
        facts.stop_known = false;
        facts.check_known = false;
        facts.backend_known = false;
        facts.cancel_recorded.reset();
        facts.history_committed.reset();
        facts.counters_present = false;
        return;
    }
    facts.origin = map_origin(result.origin);
    facts.cancel_recorded = result.cancel_recorded;
    const bool typed = result.origin == nanshe::core::InferenceWorker::SettlementOrigin::TypedEngine &&
                       result.has_typed;
    if (typed) {
        facts.result_kind = ResultKind::Typed;
        facts.typed_bound = true;
        facts.outcome = result.typed.outcome;
        facts.stop = result.typed.stop;
        facts.check = result.typed.check;
        facts.backend = result.typed.backend;
        switch (result.typed.outcome) {
        case nanshe::core::TurnOutcome::Completed:
        case nanshe::core::TurnOutcome::Partial:
        case nanshe::core::TurnOutcome::Refused:
        case nanshe::core::TurnOutcome::Failed:
        case nanshe::core::TurnOutcome::Cancelled:
            facts.outcome_known = true;
            break;
        default:
            facts.outcome_known = false;
            break;
        }
        switch (result.typed.stop) {
        case nanshe::core::StopReason::ModelEog:
        case nanshe::core::StopReason::ConfiguredStop:
        case nanshe::core::StopReason::TotalTokens:
        case nanshe::core::StopReason::Context:
        case nanshe::core::StopReason::OutputBytes:
        case nanshe::core::StopReason::Deadline:
        case nanshe::core::StopReason::Cancelled:
        case nanshe::core::StopReason::ResourcePressure:
        case nanshe::core::StopReason::DecodeError:
        case nanshe::core::StopReason::InvalidOutput:
        case nanshe::core::StopReason::UnknownLegacy:
        case nanshe::core::StopReason::AdmissionRefused:
            facts.stop_known = true;
            break;
        default:
            facts.stop_known = false;
            break;
        }
        facts.check_known = true;
        switch (result.typed.check) {
        case nanshe::core::StructureCheck::NotApplicable:
        case nanshe::core::StructureCheck::NotRun:
        case nanshe::core::StructureCheck::Passed:
        case nanshe::core::StructureCheck::Incomplete:
        case nanshe::core::StructureCheck::Invalid:
            break;
        default:
            facts.check_known = false;
            break;
        }
        facts.backend_known = true;
        switch (result.typed.backend) {
        case nanshe::core::BackendKind::Cpu:
        case nanshe::core::BackendKind::VerifiedCuda:
        case nanshe::core::BackendKind::Unverified:
        case nanshe::core::BackendKind::Mock:
            break;
        default:
            facts.backend_known = false;
            break;
        }
        facts.history_committed = result.typed.history_committed;
        facts.counters = result.typed.counters;
        facts.counters_present = true;
        return;
    }
    facts.result_kind = ResultKind::Untyped;
    facts.typed_bound = false;
    facts.history_committed.reset();
    facts.counters_present = false;
    if (facts.origin == Origin::CancelledBeforeEngine) {
        facts.outcome = nanshe::core::TurnOutcome::Cancelled;
        facts.stop = nanshe::core::StopReason::Cancelled;
        facts.outcome_known = true;
        facts.stop_known = true;
    } else {
        facts.outcome_known = false;
        facts.stop_known = false;
    }
    facts.check_known = false;
    facts.backend_known = false;
    if (facts.origin == Origin::Unknown) {
        facts.cancel_recorded.reset();
    }
}

inline void apply_composition(EventFacts& facts, Composition composition,
                              std::optional<bool> marked, std::string_view body,
                              std::string_view payload, bool typed_frame,
                              bool untyped_frame) noexcept {
    facts.composition = composition;
    facts.body = body;
    facts.payload = payload;
    if (composition == Composition::Error) {
        facts.marked.reset();
        facts.hash_body = false;
        facts.hash_payload = false;
        return;
    }
    facts.marked = marked;
    facts.hash_body = typed_frame;
    facts.hash_payload = typed_frame || untyped_frame;
}

inline bool emit_record(const Record& record) noexcept {
    const std::string_view line(record.bytes, record.length);
    SinkHook& hook = test_sink();
    ++hook.attempts;
    if (hook.fn) return hook.fn(hook.context, line);
    const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err == nullptr || err == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    if (!WriteFile(err, record.bytes, record.length, &written, nullptr) || written != record.length)
        return false;
    const char nl = '\n';
    DWORD nl_written = 0;
    return WriteFile(err, &nl, 1, &nl_written, nullptr) && nl_written == 1;
}

inline void emit_best_effort(const EventFacts& facts) noexcept {
    try {
        const auto record = make_record(facts);
        if (!record) return;
        (void)emit_record(*record);
    } catch (...) {
    }
}

} // namespace nanshe::platform::windows::fe_v1

#endif

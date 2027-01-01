// NANSHE-GROK-WIN-R05: outstanding Windows-owned telemetry contract cases.
// Compiles against existing portable libraries. Does not implement feature_execution
// and does not change production C++, CMake or NSH1/NSH2 wire.
#include <core/GenerationOutcome.h>
#include <transport/FrameProtocolV2.h>
#include <cstdint>
#include <iostream>
#include <string>

using nanshe::core::BackendKind;
using nanshe::core::GenerationResult;
using nanshe::core::StopReason;
using nanshe::core::StructureCheck;
using nanshe::core::TurnOutcome;
namespace v2 = nanshe::transport::v2;

namespace {

int g_failed = 0;

bool say(bool ok, const char* name, const char* why) {
    std::cout << (ok ? "PASS " : "FAIL ") << name;
    if (!ok) std::cout << " " << why;
    std::cout << "\n";
    if (!ok) ++g_failed;
    return ok;
}

GenerationResult typed(TurnOutcome o, StopReason s, StructureCheck c, std::string body,
                       BackendKind b = BackendKind::Cpu, std::uint32_t accepted = 0) {
    GenerationResult r;
    r.outcome = o;
    r.stop = s;
    r.check = c;
    r.backend = b;
    r.body = std::move(body);
    r.counters.accepted = accepted;
    r.counters.body_bytes = r.body.size();
    return r;
}

std::string field(const std::string& rec, const char* key) {
    const std::string needle = std::string(" ") + key + "=";
    const std::size_t at = rec.find(needle);
    if (at == std::string::npos) return {};
    const std::size_t start = at + needle.size();
    const std::size_t end = rec.find(' ', start);
    return rec.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

bool has_key(const std::string& rec, const char* key) {
    return rec.find(std::string(" ") + key + "=") != std::string::npos;
}

void emit_record(const char* name, const std::string& rec) {
    std::cout << "RECORD " << name << " " << rec << "\n";
}

}  // namespace

int main() {
    {
        const GenerationResult r = typed(TurnOutcome::Completed, StopReason::ModelEog,
                                         StructureCheck::NotApplicable, "abc", BackendKind::Cpu, 1);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 1, true);
        emit_record("compat_b02_golden", rec);
        const std::string golden =
            "nsh1-completion v=1 seq=1 budget=adaptive outcome=completed stop=model-eog check=not-applicable backend=cpu "
            "delivery=frame marked=0 payload_bytes=3 "
            "payload_sha256=ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad "
            "body_bytes=3 accepted=1 fences_checked=0 fences_unchecked=0 fences_unlabelled=0 fences_unclosed=0";
        say(rec == golden, "compat_b02_golden", "existing v=1 golden line remains unchanged");
        say(d.payload.find("nsh1-completion") == std::string::npos &&
                d.payload.find("feature_execution") == std::string::npos,
            "carrier_payload_excludes_telemetry",
            "NSH1 composed payload does not carry stderr telemetry");
        say(field(rec, "delivery") == "frame", "carrier_delivery_is_intended_composition",
            "delivery=frame describes intended composition");
    }
    {
        GenerationResult r = typed(TurnOutcome::Completed, StopReason::ModelEog,
                                   StructureCheck::Passed, "abc", BackendKind::Cpu, 1);
        r.counters.prompt_tokens = 11;
        r.counters.sampled = 4;
        r.counters.emitted = 1;
        r.counters.context_tokens = 2048;
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 41, true);
        say(field(rec, "accepted") == "1", "token_accepted_exported", "accepted remains the exported token count");
        say(!has_key(rec, "prompt_tokens") && !has_key(rec, "sampled") && !has_key(rec, "emitted") &&
                !has_key(rec, "input_tokens") && !has_key(rec, "prefill_tokens"),
            "token_unpublished_counts_absent",
            "prompt/sampled/emitted/input/prefill stay unpublished");
        say(!has_key(rec, "total_tokens") && !has_key(rec, "deadline_ms") && !has_key(rec, "max_body_bytes") &&
                !has_key(rec, "body_byte_budget"),
            "budget_ceilings_unpublished",
            "plan ceilings are not on nsh1-completion v=1");
        const std::string legacy = v2::v1_completion_record(r, d, 42, false);
        say(field(rec, "budget") == "adaptive" && field(legacy, "budget") == "legacy",
            "budget_legacy_adaptive_only", "budget is only legacy or adaptive");
    }
    {
        const GenerationResult r = typed(TurnOutcome::Cancelled, StopReason::Cancelled,
                                         StructureCheck::NotRun, "", BackendKind::Cpu, 0);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 43, true);
        emit_record("cancelled_empty_error", rec);
        say(d.is_error && field(rec, "outcome") == "cancelled" && field(rec, "stop") == "cancelled",
            "cancelled_empty_error", "empty cancel stays cancelled");
        say(field(rec, "delivery") == "error" && field(rec, "payload_bytes") == "unknown" &&
                field(rec, "payload_sha256") == "unknown",
            "cancelled_empty_error", "empty cancel does not hash the error string");
        say(field(rec, "accepted") == "0" && field(rec, "body_bytes") == "0",
            "cancelled_empty_error", "typed zeroes stay zero");
    }
    {
        const std::string footer = "\n\n[Verified read-only source, NOT model-generated]\nR05FOOT";
        const GenerationResult r = typed(TurnOutcome::Completed, StopReason::ModelEog,
                                         StructureCheck::Passed, "abc", BackendKind::Cpu, 1);
        const auto d = v2::compose_v1_reply(r, footer, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 44, true);
        emit_record("footer_payload", rec);
        say(!d.is_error && d.payload == std::string("abc") + footer, "footer_payload",
            "footer is appended to the composed payload");
        say(field(rec, "payload_bytes") == "61", "footer_payload", "payload_bytes includes the footer");
        say(field(rec, "payload_sha256") == "edf0734cc6c5e7f968f73bafec483723a31a0feb4d0d8d0452303bdde722829a",
            "footer_payload", "digest covers body plus footer");
        say(field(rec, "payload_sha256") != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            "footer_payload", "body-only digest is not the composed digest");
        say(rec.find("R05FOOT") == std::string::npos && rec.find("Verified") == std::string::npos,
            "footer_payload", "footer text stays off the record");
        say(field(rec, "body_bytes") == "3", "footer_payload", "body_bytes remains the canonical body size");
    }
    {
        const GenerationResult r = typed(TurnOutcome::Cancelled, StopReason::Cancelled,
                                         StructureCheck::NotRun, "abc", BackendKind::Cpu, 3);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 45, true);
        say(d.marked && field(rec, "payload_sha256") != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            "digest_negative_body_forgery",
            "marked cancelled payload digest is not the body digest");
        say(field(rec, "outcome") == "cancelled" && field(rec, "marked") == "1",
            "cancel_prefix_not_completed",
            "cancelled prefix is not reported as completed");
    }
    {
        const GenerationResult r = typed(TurnOutcome::Partial, StopReason::Deadline,
                                         StructureCheck::Passed, "xy", BackendKind::Cpu, 2);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 46, true);
        say(has_key(rec, "seq") && !has_key(rec, "ticket") && !has_key(rec, "instance") &&
                !has_key(rec, "source_commit") && !has_key(rec, "settled_ticket"),
            "correlation_seq_not_ticket",
            "seq is present; ticket, instance and source commit are not");
        say(rec.find("feature_execution") == std::string::npos, "feature_execution_still_absent",
            "R05 does not emit a feature_execution record");
    }
    return g_failed ? 1 : 0;
}

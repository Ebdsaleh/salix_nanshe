// NANSHE-GROK-WIN-R04: Windows-owned completion-telemetry gap tests.
// Compiles against the already-built portable libraries. Does not register a CTest
// and does not change production C++, CMake or NSH1/NSH2 wire.
#include <core/GenerationOutcome.h>
#include <transport/FrameProtocolV2.h>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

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

bool printable_line(const std::string& rec) {
    if (rec.empty() || rec.size() >= 512 || rec.find('\n') != std::string::npos) return false;
    for (const char ch : rec)
        if (static_cast<unsigned char>(ch) < 0x20 || static_cast<unsigned char>(ch) > 0x7e) return false;
    return true;
}

void emit_record(const char* name, const std::string& rec) {
    std::cout << "RECORD " << name << " " << rec << "\n";
}

}  // namespace

int main() {
    {
        const GenerationResult r = typed(TurnOutcome::Completed, StopReason::ModelEog,
                                         StructureCheck::NotApplicable, "z", BackendKind::Cpu, 0);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 21, true);
        emit_record("accepted_zero", rec);
        say(!d.is_error && d.payload == "z", "accepted_zero", "verbatim payload");
        say(field(rec, "accepted") == "0", "accepted_zero", "typed accepted=0 must print 0");
        say(field(rec, "payload_sha256") == "594e519ae499312b29433b7dd8a97ff068defcba9755b6d5d00e84c524d67b06",
            "accepted_zero", "independent SHA-256 of z");
        say(printable_line(rec), "accepted_zero", "printable body-free line");
    }
    {
        const std::string rec = v2::v1_completion_record_without_payload(nullptr, false, 22, false);
        emit_record("untyped_unknown", rec);
        say(field(rec, "accepted") == "unknown", "untyped_unknown", "missing typed result stays unknown");
        say(field(rec, "body_bytes") == "unknown", "untyped_unknown", "missing body_bytes stays unknown");
        say(field(rec, "payload_sha256") == "unknown", "untyped_unknown", "missing payload stays unknown");
    }
    {
        const GenerationResult r = typed(TurnOutcome::Cancelled, StopReason::Cancelled,
                                         StructureCheck::NotRun, "abc", BackendKind::Cpu, 3);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 23, true);
        emit_record("cancelled_prefix", rec);
        const std::string want =
            "abc\n\n[Nanshe: response incomplete: cancelled, stop=cancelled; 3 of 3 bytes shown]";
        say(!d.is_error && d.marked && d.payload == want, "cancelled_prefix", "cancelled prefix is marked");
        say(field(rec, "outcome") == "cancelled" && field(rec, "stop") == "cancelled",
            "cancelled_prefix", "outcome and stop stay correlated");
        say(field(rec, "delivery") == "frame" && field(rec, "marked") == "1",
            "cancelled_prefix", "cancelled prefix is a marked frame");
        say(field(rec, "body_bytes") == "3" && field(rec, "accepted") == "3",
            "cancelled_prefix", "typed counters remain measured");
        say(field(rec, "payload_bytes") == "81", "cancelled_prefix", "composed payload length");
        say(field(rec, "payload_sha256") == "dde67c8abd84873d719e7c3aab1561718e4e11f19e0fadf4eef64a4e04ffb4dd",
            "cancelled_prefix", "digest covers the marked payload");
        say(rec.find("abc") == std::string::npos, "cancelled_prefix", "record stays body-free");
    }
    {
        const GenerationResult r = typed(TurnOutcome::Refused, StopReason::AdmissionRefused,
                                         StructureCheck::NotRun, "", BackendKind::Unverified, 0);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 24, true);
        emit_record("refused_error", rec);
        say(d.is_error, "refused_error", "refused composes an error payload");
        say(field(rec, "outcome") == "refused" && field(rec, "stop") == "admission-refused",
            "refused_error", "refused names stay correlated");
        say(field(rec, "delivery") == "error" && field(rec, "payload_bytes") == "unknown" &&
                field(rec, "payload_sha256") == "unknown",
            "refused_error", "error path never hashes the internal error string");
        say(field(rec, "accepted") == "0" && field(rec, "backend") == "unverified",
            "refused_error", "typed zero and unverified backend remain named");
        say(rec.find("Nanshe: no answer") == std::string::npos, "refused_error", "error text stays off the record");
    }
    {
        const std::pair<StopReason, const char*> stops[] = {
            {StopReason::None, "none"},
            {StopReason::ConfiguredStop, "configured-stop"},
            {StopReason::StepBudget, "step-budget"},
            {StopReason::TotalTokens, "total-tokens"},
            {StopReason::Context, "context"},
            {StopReason::OutputBytes, "output-bytes"},
            {StopReason::ResourcePressure, "resource-pressure"},
            {StopReason::InvalidOutput, "invalid-output"},
            {StopReason::UnknownLegacy, "unknown-legacy"},
        };
        bool ok = true;
        for (const auto& s : stops) {
            const GenerationResult r = typed(TurnOutcome::Partial, s.first, StructureCheck::Incomplete, "p");
            v2::LegacyDelivery given;
            given.payload = "p";
            given.marked = true;
            const std::string rec = v2::v1_completion_record(r, given, 30, true);
            if (field(rec, "stop") != s.second) {
                std::cerr << "stop " << s.second << " got " << field(rec, "stop") << "\n";
                ok = false;
            }
        }
        say(ok, "remaining_stop_names", "allowlisted stop names not covered by b02");
    }
    {
        const GenerationResult incomplete = typed(TurnOutcome::Failed, StopReason::InvalidOutput,
                                                  StructureCheck::Invalid, "", BackendKind::Mock, 0);
        v2::LegacyDelivery given;
        given.payload = "x";
        const std::string rec = v2::v1_completion_record(incomplete, given, 31, false);
        emit_record("failed_invalid_mock", rec);
        say(field(rec, "outcome") == "failed" && field(rec, "stop") == "invalid-output" &&
                field(rec, "check") == "invalid" && field(rec, "backend") == "mock" &&
                field(rec, "budget") == "legacy",
            "failed_invalid_mock", "remaining check/backend/budget names");
        const GenerationResult notrun = typed(TurnOutcome::Completed, StopReason::ConfiguredStop,
                                              StructureCheck::NotRun, "ok", BackendKind::Cpu, 2);
        const auto d = v2::compose_v1_reply(notrun, {}, 16384);
        const std::string rec2 = v2::v1_completion_record(notrun, d, 32, true);
        say(field(rec2, "check") == "not-run" && field(rec2, "stop") == "configured-stop",
            "configured_stop_not_run", "configured-stop and not-run names");
    }
    {
        GenerationResult r = typed(TurnOutcome::Completed, StopReason::ModelEog,
                                   StructureCheck::Passed, "abc", BackendKind::Cpu, 1);
        r.counters.prompt_tokens = 11;
        r.counters.sampled = 4;
        r.counters.emitted = 1;
        r.counters.slices = 1;
        r.counters.context_tokens = 2048;
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 33, true);
        const std::string human = nanshe::core::describe_result(r);
        say(!has_key(rec, "prompt_tokens") && !has_key(rec, "sampled") && !has_key(rec, "emitted") &&
                !has_key(rec, "slices") && !has_key(rec, "context") && !has_key(rec, "ticket"),
            "completion_omits_unpublished_counters",
            "nsh1-completion v=1 does not export prompt/sampled/emitted/slices/context/ticket");
        say(human.find("prompt_tokens=11") != std::string::npos && human.find("sampled=4") != std::string::npos &&
                human.find("emitted=1") != std::string::npos && human.find("context=2048") != std::string::npos,
            "describe_result_prints_measured_counters",
            "operator line prints the unpublished counters");
        GenerationResult zeros;
        zeros.outcome = TurnOutcome::Failed;
        zeros.stop = StopReason::DecodeError;
        const std::string zero_line = nanshe::core::describe_result(zeros);
        say(zero_line.find("prompt_tokens=0") != std::string::npos &&
                zero_line.find("accepted=0") != std::string::npos,
            "describe_result_zero_not_unknown",
            "describe_result prints numeric defaults; it has no unknown token");
    }
    {
        std::string body = "caf\xc3\xa9\r\npath C:\\Users\\someone\\notes.txt";
        const GenerationResult r = typed(TurnOutcome::Completed, StopReason::ModelEog,
                                         StructureCheck::Passed, body, BackendKind::Cpu, 2);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 34, true);
        emit_record("utf8_crlf_path", rec);
        say(!d.is_error && d.payload == body, "utf8_crlf_path", "UTF-8 CRLF payload stays verbatim");
        say(field(rec, "payload_bytes") == std::to_string(body.size()), "utf8_crlf_path", "byte count is raw bytes");
        say(rec.find("caf") == std::string::npos && rec.find("someone") == std::string::npos &&
                rec.find("notes") == std::string::npos,
            "utf8_crlf_path", "Windows path and body text stay off the record");
        say(printable_line(rec), "utf8_crlf_path", "record remains printable ASCII");
    }
    {
        const GenerationResult a = typed(TurnOutcome::Completed, StopReason::ModelEog,
                                         StructureCheck::NotApplicable, "a", BackendKind::Cpu, 1);
        const GenerationResult b = typed(TurnOutcome::Partial, StopReason::TotalTokens,
                                         StructureCheck::Passed, "bb", BackendKind::Cpu, 2);
        const auto da = v2::compose_v1_reply(a, {}, 16384);
        const auto db = v2::compose_v1_reply(b, {}, 16384);
        const std::string ra = v2::v1_completion_record(a, da, 1, true);
        const std::string rb = v2::v1_completion_record(b, db, 2, true);
        say(field(ra, "seq") == "1" && field(rb, "seq") == "2", "seq_correlation", "seq is the supplied ticket counter");
        say(field(ra, "outcome") == "completed" && field(rb, "outcome") == "partial" &&
                field(rb, "stop") == "total-tokens",
            "seq_correlation", "each seq keeps its own outcome and stop");
        say(ra != rb, "seq_correlation", "two turns do not share one record");
    }
    {
        const GenerationResult r = typed(TurnOutcome::Completed, StopReason::ModelEog,
                                         StructureCheck::NotApplicable, "", BackendKind::Cpu, 0);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 35, true);
        emit_record("empty_completed_error", rec);
        say(d.is_error && field(rec, "delivery") == "error" && field(rec, "payload_sha256") == "unknown",
            "empty_completed_error", "empty completed body is an error with unknown payload");
        say(field(rec, "body_bytes") == "0" && field(rec, "accepted") == "0",
            "empty_completed_error", "typed zeroes stay zero on the error path");
    }
    {
        const std::string rec = v2::v1_completion_record_without_payload(nullptr, true, 36, true);
        say(rec.find("feature_execution") == std::string::npos, "feature_execution_absent",
            "existing completion record is not a feature_execution hook");
    }
    return g_failed ? 1 : 0;
}

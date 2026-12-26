// NANSHE-RESPONSE-DELIVERY-2X-M01: the effective response ceiling, and proof that a longer
// answer is delivered without silent truncation.
//
// The binding gate on ERIDU is the adaptive per-intent generation grant: a token total AND a
// wall deadline sized for each other (measured ERIDU Granite 3.3 Q4_K_M CPU decode 3.70-4.20
// tok/s, VirtualCompany native run NANSHE-20261220-001933-11d7d7a3). The byte ceilings (64 KiB
// chat-tools/NSH1 frame, 16 KiB VCCC v1 store) are far above what those grants can emit.
// Model-free: scripted token backend, fake clock, the real planner, turn loop, worker and
// NSH1 v1 composer.
#include <core/GenerationOutcome.h>
#include <core/GenerationTurn.h>
#include <core/IEngine.h>
#include <core/ITypedEngine.h>
#include <core/InferencePlanner.h>
#include <core/InferenceWorker.h>
#include <transport/FrameProtocol.h>
#include <transport/FrameProtocolV2.h>
#include <datapacket/Sha256.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace nanshe::core;
namespace v2 = nanshe::transport::v2;

namespace {
constexpr std::int32_t EOG = 0;

// Values before this milestone (49f2cd1), kept as the reference for exactly 2x.
struct Before { TaskIntent intent; std::uint32_t first, total; std::uint64_t deadline_ms; };
constexpr Before kBefore[] = {
    {TaskIntent::QuickChat, 64, 128, 30000}, {TaskIntent::Explain, 128, 384, 90000},
    {TaskIntent::Code, 256, 768, 180000},    {TaskIntent::Analysis, 192, 640, 180000},
    {TaskIntent::Research, 192, 512, 180000}};
constexpr std::uint32_t kBeforeMaxTotal = 1024;
constexpr std::uint64_t kBeforeHardDeadline = 180000;

struct Clock final : IMonoClock {
    std::uint64_t t = 1000;
    std::uint64_t now_ms() const override { return t; }
};
// Plays `pieces` (token i+1 = pieces[i]) then EOG. Optional clock step per sample (decode
// throughput) and a cancel flag raised after a given number of samples.
struct Backend final : ITokenBackend {
    std::vector<std::string> pieces;
    std::size_t next = 0;
    Clock* clock = nullptr;
    std::uint64_t ms_per_token = 0;
    std::atomic<bool>* cancel = nullptr;
    int cancel_after = -1;
    int samples = 0;
    bool sample(std::int32_t& token) override {
        ++samples;
        if (clock) clock->t += ms_per_token;
        if (cancel && cancel_after >= 0 && samples > cancel_after) cancel->store(true);
        if (next >= pieces.size()) { token = EOG; return true; }
        token = static_cast<std::int32_t>(++next);
        return true;
    }
    bool end_of_generation(std::int32_t t) const override { return t == EOG; }
    bool piece(std::int32_t t, std::string& out) override {
        out = (t >= 1 && static_cast<std::size_t>(t) <= pieces.size()) ? pieces[static_cast<std::size_t>(t) - 1] : std::string();
        return true;
    }
    bool decode(std::int32_t, std::uint32_t) override { return true; }
};
std::vector<std::string> distinct(std::size_t n, std::size_t width = 0) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < n; ++i) {
        std::string s = std::to_string(i) + " ";
        if (s.size() < width) s.insert(0, width - s.size(), 'w');
        out.push_back(s);
    }
    return out;
}
std::string join(const std::vector<std::string>& v, std::size_t n) {
    std::string s;
    for (std::size_t i = 0; i < n && i < v.size(); ++i) s += v[i];
    return s;
}
TurnPlan plan(TaskIntent intent, std::uint32_t prompt, Clock& c, std::uint64_t client_body = 0, std::uint64_t client_deadline = 0) {
    PlanInput in;
    in.intent = intent;
    in.input_tokens = prompt;
    in.runtime_context = 2048;
    in.now_ms = c.now_ms();
    in.client_max_body_bytes = client_body;
    in.client_deadline_ms = client_deadline;
    return plan_turn(in, PlannerPolicy{});
}
GenerationResult run(Backend& b, Clock& c, const TurnPlan& p, std::uint32_t prompt, const std::atomic<bool>* cancel = nullptr) {
    GenerationTurn turn(b, c, prompt, p.context_tokens, p.limits());
    return run_generation_turn(turn, p.continuation(), p.intent, BackendKind::Mock, cancel, nullptr);
}
bool inv(const GenerationResult& r) {
    std::string why;
    if (result_invariants_hold(r, &why)) return true;
    std::cerr << "invariant: " << why << " | " << describe_result(r) << "\n";
    return false;
}
bool valid_utf8(const std::string& s) {
    bool invalid = false;
    return complete_utf8_prefix(s, invalid) == s.size() && !invalid;
}
bool say(bool ok, const std::string& what) {
    if (!ok) std::cerr << "FAILED: " << what << "\n";
    return ok;
}

// Typed engine that runs the REAL planner and turn loop over a scripted backend, as
// Llama_Engine does, so the worker path is exercised end to end without a model.
struct PlannedEngine final : IEngine, ITypedEngine {
    std::vector<std::string> pieces;
    bool load_model_asset(const std::string&) override { return true; }
    void unload_model_asset() override {}
    std::string predict_next_sequence(const std::string&) override { return "legacy"; }
    std::size_t get_memory_footprint() const override { return 0; }
    void clear_compute_state() override {}
    GenerationResult generate_turn(std::string_view, const TypedTurnOptions& o) override {
        Clock c;
        Backend b;
        b.pieces = pieces;
        PlanInput in;
        in.intent = o.intent;
        in.input_tokens = 40;
        in.runtime_context = 2048;
        in.now_ms = c.now_ms();
        in.client_max_body_bytes = o.client_max_body_bytes;
        const TurnPlan p = plan_turn(in, PlannerPolicy{});
        GenerationTurn turn(b, c, 40, p.context_tokens, p.limits());
        GenerationResult r = run_generation_turn(turn, p.continuation(), p.intent, BackendKind::Mock, o.cancel, nullptr);
        r.plan = describe_plan(p);
        return r;
    }
};

using Fn = std::function<bool()>;
// D-B02-5 telemetry oracle. Parses a completion record by exact field order and checks it
// against INDEPENDENT expectations: the test's own idea of the intended payload bytes and its own
// SHA-256 of them. It must reject the existing human stderr line and a digest of other bytes.
const char* const kRecordKeys[] = {"seq", "budget", "outcome", "stop", "check", "backend", "delivery", "marked",
                                   "payload_bytes", "payload_sha256", "body_bytes", "accepted", "fences_checked",
                                   "fences_unchecked", "fences_unlabelled", "fences_unclosed"};
struct Record {
    bool ok = false;
    std::string why;
    std::vector<std::pair<std::string, std::string>> kv;
    std::string get(const std::string& k) const {
        for (const auto& p : kv) if (p.first == k) return p.second;
        return "<absent>";
    }
};
Record parse_record(const std::string& line) {
    Record r;
    if (line.size() >= 512) { r.why = "record is not under 512 bytes"; return r; }
    for (const char c : line)
        if (c < 0x20 || c > 0x7e) { r.why = "record has a non-printable byte"; return r; }
    const std::string head = "nsh1-completion v=1";
    if (line.compare(0, head.size(), head) != 0) { r.why = "missing nsh1-completion v=1 header"; return r; }
    std::size_t pos = head.size();
    for (const char* key : kRecordKeys) {
        if (pos >= line.size() || line[pos] != ' ') { r.why = std::string("missing field ") + key; return r; }
        const std::size_t end = std::min(line.find(' ', pos + 1), line.size());
        const std::string tok = line.substr(pos + 1, end - pos - 1);
        const std::size_t eq = tok.find('=');
        if (eq == std::string::npos || tok.substr(0, eq) != key || eq + 1 == tok.size() ||
            tok.find('=', eq + 1) != std::string::npos) { r.why = std::string("bad field ") + key; return r; }
        r.kv.emplace_back(key, tok.substr(eq + 1));
        pos = end;
    }
    if (pos != line.size()) { r.why = "trailing text after the last field"; return r; }
    r.ok = true;
    return r;
}
std::string hex_sha256(const std::string& bytes) {
    const auto d = salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
    static const char hex[] = "0123456789abcdef";
    std::string h;
    for (const std::uint8_t b : d) { h.push_back(hex[b >> 4]); h.push_back(hex[b & 15]); }
    return h;
}
// The record describes exactly `intended` as the delivered Response bytes.
bool record_describes(const std::string& line, const std::string& intended, std::string* why = nullptr) {
    const Record r = parse_record(line);
    std::string w = r.ok ? "" : r.why;
    if (r.ok && r.get("delivery") != "frame") w = "delivery is not frame";
    else if (r.ok && r.get("payload_bytes") != std::to_string(intended.size())) w = "payload_bytes differs from the intended bytes";
    else if (r.ok && r.get("payload_sha256") != hex_sha256(intended)) w = "payload_sha256 is not the digest of the intended bytes";
    if (why) *why = w;
    return w.empty();
}
GenerationResult typed_result(TurnOutcome o, StopReason s, StructureCheck c, std::string body,
                              BackendKind b = BackendKind::Cpu, std::uint32_t accepted = 0) {
    GenerationResult r;
    r.outcome = o; r.stop = s; r.check = c; r.backend = b; r.body = std::move(body);
    r.counters.accepted = accepted;
    r.counters.body_bytes = r.body.size();
    return r;
}
bool fields_are(const Record& r, std::initializer_list<std::pair<const char*, std::string>> want) {
    for (const auto& w : want)
        if (r.get(w.first) != w.second) {
            std::cerr << "FAILED: field " << w.first << "=" << r.get(w.first) << " want " << w.second << "\n";
            return false;
        }
    return true;
}
std::size_t count_of(const std::string& hay, const std::string& needle) {
    std::size_t n = 0;
    for (std::size_t p = hay.find(needle); p != std::string::npos; p = hay.find(needle, p + 1)) ++n;
    return n;
}

struct Case { const char* name; Fn fn; };
std::vector<Case> cases() { return {
    {"rd2x_grant_table_exactly_doubled", [] {
        bool ok = true;
        for (const auto& b : kBefore) {
            const IntentGrant g = candidate_grant(b.intent);
            ok = say(g.first_tokens == 2 * b.first && g.total_tokens == 2 * b.total && g.deadline_ms == 2 * b.deadline_ms,
                     std::string("grant 2x for ") + intent_name(b.intent)) && ok;
        }
        const PlannerPolicy p{};
        ok = say(p.max_total_tokens == 2 * kBeforeMaxTotal, "hard token ceiling 2x") && ok;
        ok = say(p.hard_deadline_ms == 2 * kBeforeHardDeadline, "hard deadline 2x") && ok;
        // Not inflated: native context and byte ceilings are unchanged.
        ok = say(p.context_ceiling == 2048 && p.max_body_bytes == 65536 && p.max_continuations == 2 && p.guard_tokens == 16,
                 "context, byte ceiling, continuations and guard unchanged") && ok;
        return ok; }},
    {"rd2x_effective_reach_exactly_doubled", [] {
        // What a turn can actually deliver is min(total, first + max_continuations * step).
        // Analysis was already slice-limited before (192 + 2*192 = 576 of a nominal 640); that
        // shape is kept, so its effective reach doubles too (1152 of a nominal 1280). The plan now
        // states that reachable total, and the history window reserves exactly it.
        bool ok = true;
        for (const auto& b : kBefore) {
            Clock c;
            const TurnPlan p = plan(b.intent, 100, c);
            const std::uint64_t reach = std::min<std::uint64_t>(p.total_tokens, p.first_tokens + static_cast<std::uint64_t>(p.step_tokens) * p.max_continuations);
            const std::uint64_t needed = (b.total - b.first + b.first - 1) / b.first;
            const std::uint64_t before = std::min<std::uint64_t>(b.total, b.first + static_cast<std::uint64_t>(b.first) * std::min<std::uint64_t>(2, needed));
            ok = say(p.admitted && p.total_tokens == reach && reach == 2 * before && output_reserve(b.intent, PlannerPolicy{}) == reach &&
                     p.deadline_ms - c.now_ms() == 2 * b.deadline_ms,
                     std::string("effective 2x for ") + intent_name(b.intent) + " (" + std::to_string(before) + " -> " + std::to_string(reach) + ")") && ok;
        }
        return ok; }},
    {"rd2x_same_tokens_per_second_assumption", [] {
        // Tokens and deadline doubled together: the throughput each grant assumes is unchanged,
        // so a doubled token total is not immediately eaten by an unchanged deadline.
        bool ok = true;
        for (const auto& b : kBefore) {
            const IntentGrant g = candidate_grant(b.intent);
            ok = say(g.total_tokens * b.deadline_ms == b.total * g.deadline_ms, std::string("ratio kept for ") + intent_name(b.intent)) && ok;
        }
        return ok; }},
    {"rd2x_context_not_inflated_and_still_binds", [] {
        Clock c;
        PlanInput in; in.intent = TaskIntent::Code; in.input_tokens = 1500; in.runtime_context = 4096; in.now_ms = c.now_ms();
        const TurnPlan p = plan_turn(in, PlannerPolicy{});
        PlanInput full = in; full.input_tokens = 2040;
        const TurnPlan q = plan_turn(full, PlannerPolicy{});
        return say(p.admitted && p.context_tokens == 2048 && p.total_tokens == 2048 - 1500 - 16, "context binds Code") &&
               say(!q.admitted && q.failure == InferenceFailureCode::ContextLimit, "no room refused"); }},
    {"rd2x_quickchat_longer_than_old_ceiling_completes", [] {
        // 200 tokens: above the old QuickChat total (128), within the new one (256).
        Clock c; Backend b; b.pieces = distinct(200);
        const TurnPlan p = plan(TaskIntent::QuickChat, 30, c);
        const GenerationResult r = run(b, c, p, 30);
        const std::string expect = join(b.pieces, 200);
        return inv(r) && say(r.outcome == TurnOutcome::Completed && r.stop == StopReason::ModelEog, "completed at EOG") &&
               say(r.body == expect && r.counters.body_bytes == expect.size() && r.counters.accepted == 200 && r.counters.emitted == 200,
                   "exact bytes and token accounting"); }},
    {"rd2x_explain_longer_than_old_ceiling_completes", [] {
        Clock c; Backend b; b.pieces = distinct(700);
        const TurnPlan p = plan(TaskIntent::Explain, 50, c);
        const GenerationResult r = run(b, c, p, 50);
        return inv(r) && say(r.outcome == TurnOutcome::Completed && r.body == join(b.pieces, 700) && r.counters.slices == 3,
                             "700 tokens delivered in 3 same-turn slices"); }},
    {"rd2x_above_new_ceiling_is_partial_never_completed", [] {
        Clock c; Backend b; b.pieces = distinct(300);
        const TurnPlan p = plan(TaskIntent::QuickChat, 30, c);
        const GenerationResult r = run(b, c, p, 30);
        const std::string expect = join(b.pieces, 256);
        return inv(r) && say(r.outcome == TurnOutcome::Partial && r.stop == StopReason::TotalTokens, "partial total-tokens") &&
               say(r.body == expect && r.counters.body_bytes == expect.size() && r.counters.accepted == 256, "exactly the first 256 tokens") &&
               say(!operator_outcome_note(r).empty(), "operator note explains the stop"); }},
    {"rd2x_utf8_split_across_continuation_and_at_ceiling", [] {
        // A 3-byte check mark split over two tokens at the first slice boundary (token 128/129),
        // and a 4-byte emoji torn exactly at the new total ceiling (token 256 of 257).
        Clock c; Backend b;
        for (int i = 0; i < 127; ++i) b.pieces.push_back("a");
        b.pieces.push_back("\xE2\x9C");        // token 128: first half of U+2713
        b.pieces.push_back("\x93");            // token 129: completes it in the next slice
        while (b.pieces.size() < 255) b.pieces.push_back("b");
        b.pieces.push_back("\xF0\x9F");        // token 256: first half of U+1F600
        b.pieces.push_back("\x98\x80");        // token 257: never accepted (ceiling)
        const TurnPlan p = plan(TaskIntent::QuickChat, 30, c);
        const GenerationResult r = run(b, c, p, 30);
        const std::string expect = std::string(127, 'a') + "\xE2\x9C\x93" + std::string(126, 'b');
        return inv(r) && say(r.outcome == TurnOutcome::Partial && r.stop == StopReason::TotalTokens, "partial at ceiling") &&
               say(r.body == expect && valid_utf8(r.body), "split code point joined exactly, torn one withheld") &&
               say(r.counters.dropped_incomplete_bytes == 2 && r.counters.body_bytes == expect.size(), "withheld bytes counted"); }},
    {"rd2x_eridu_cpu_throughput_code_answer_completes", [] {
        // 250 ms per token = 4.0 tok/s, inside the measured ERIDU CPU range. A 1,400-token code
        // answer needs 350 s: the new 360 s / 1,536-token Code grant completes it; the old
        // 180 s / 768-token grant could deliver at most ~720 tokens.
        Clock c; Backend b; b.pieces = distinct(1400); b.clock = &c; b.ms_per_token = 250;
        const TurnPlan p = plan(TaskIntent::Code, 200, c);
        const GenerationResult r = run(b, c, p, 200);
        return inv(r) && say(r.outcome == TurnOutcome::Completed && r.body == join(b.pieces, 1400), "complete code answer"); }},
    {"rd2x_deadline_still_reports_partial", [] {
        // Slower than the grant assumes (500 ms/token): the doubled deadline still stops the
        // turn honestly as Partial (deadline) with the exact prefix, never Completed.
        Clock c; Backend b; b.pieces = distinct(400); b.clock = &c; b.ms_per_token = 500;
        const TurnPlan p = plan(TaskIntent::QuickChat, 30, c);
        const GenerationResult r = run(b, c, p, 30);
        return inv(r) && say(r.outcome == TurnOutcome::Partial && r.stop == StopReason::Deadline, "partial deadline") &&
               say(r.counters.accepted == 120 && r.body == join(b.pieces, 120), "exact prefix within 60 s (120 x 500 ms)"); }},
    {"rd2x_cancellation_past_old_ceiling", [] {
        Clock c; Backend b; b.pieces = distinct(600);
        std::atomic<bool> cancel{false};
        b.cancel = &cancel; b.cancel_after = 500;
        const TurnPlan p = plan(TaskIntent::Explain, 50, c);
        const GenerationResult r = run(b, c, p, 50, &cancel);
        return inv(r) && say(r.outcome == TurnOutcome::Cancelled && r.stop == StopReason::Cancelled, "cancelled") &&
               say(r.counters.accepted == 501 && r.body == join(b.pieces, 501), "prefix beyond the old 384-token ceiling kept exactly"); }},
    {"rd2x_byte_ceiling_partial_not_silent", [] {
        // Chat-tools asks for at most 65,536 body bytes. 2,048 tokens of 40 bytes would be
        // 81,920 bytes: the turn stops as Partial (output-bytes) on a code-point boundary.
        Clock c; Backend b; b.pieces = distinct(2048, 40);
        TurnPlan p = plan(TaskIntent::Code, 20, c, 65536);
        p.total_tokens = 2048; p.first_tokens = p.step_tokens = 1024; p.max_continuations = 1;   // isolate the byte gate
        const GenerationResult r = run(b, c, p, 20);
        return inv(r) && say(r.outcome == TurnOutcome::Partial && r.stop == StopReason::OutputBytes, "partial output-bytes") &&
               say(r.body.size() == 65536 && r.body == join(b.pieces, 2048).substr(0, 65536), "exactly 65,536 bytes kept"); }},
    {"rd2x_chat_tools_byte_ceiling_not_binding", [] {
        // The largest doubled grant (2,048 tokens) at 16 bytes per token is 32 KiB: half of the
        // chat-tools 64 KiB ceiling. That ceiling is not the cutoff and is left unchanged.
        Clock c; Backend b; b.pieces = distinct(1536, 16);
        const TurnPlan p = plan(TaskIntent::Code, 40, c, 65536);
        const GenerationResult r = run(b, c, p, 40);
        return inv(r) && say(p.max_body_bytes == 65536 && r.outcome == TurnOutcome::Partial && r.stop == StopReason::TotalTokens &&
                             r.body.size() == 1536u * 16u, "token grant binds before bytes"); }},
    {"rd2x_pipe_clamped_by_vccc_header_wait", [] {
        // NSH1 pipe: VCCC waits 300 s for the response header, so the pipe passes a 240 s client
        // deadline. Short grants are fully doubled; Code/Analysis/Research stop at 240 s.
        Clock c;
        const std::uint64_t pipe = c.now_ms() + 240000;
        const TurnPlan quick = plan(TaskIntent::QuickChat, 30, c, 16000, pipe);
        const TurnPlan explain = plan(TaskIntent::Explain, 30, c, 16000, pipe);
        const TurnPlan code = plan(TaskIntent::Code, 30, c, 16000, pipe);
        return say(quick.deadline_ms - c.now_ms() == 60000 && explain.deadline_ms - c.now_ms() == 180000, "short grants doubled over the pipe") &&
               say(code.deadline_ms == pipe && code.total_tokens == 1536, "code clamped to the VCCC-imposed 240 s"); }},
    {"rd2x_v1_reply_carries_doubled_answer", [] {
        // 2,048 tokens x 4 bytes = 8 KiB plus a 600-byte verified footer fits the VCCC v1 16 KiB
        // store verbatim; a larger body is marked "N of M bytes shown", never silently cut.
        GenerationResult r; r.outcome = TurnOutcome::Completed; r.stop = StopReason::ModelEog; r.body = std::string(8192, 'd');
        const std::string footer = "\n\n[Verified read-only source, NOT model-generated]\n" + std::string(600, 'e');
        const auto a = v2::compose_v1_reply(r, footer, 16384);
        GenerationResult big = r; big.body = std::string(17000, 'd');
        const auto b = v2::compose_v1_reply(big, footer, 16384);
        nanshe::transport::FrameBytes fb{};
        return say(a.payload == r.body + footer && !a.marked && !a.is_error, "verbatim") &&
               say(b.marked && b.payload.size() <= 16384 && b.payload.find("of 17000 bytes shown") != std::string::npos, "marked") &&
               say(nanshe::transport::encode_header(nanshe::transport::FrameType::Response, static_cast<std::uint32_t>(a.payload.size()), fb),
                   "NSH1 frame accepts it"); }},
    {"rd2x_worker_delivers_long_answer_end_to_end", [] {
        auto e = std::make_unique<PlannedEngine>();
        e->pieces = distinct(700);
        const std::string expect = join(e->pieces, 700);
        InferenceWorker w(std::move(e), 1, 1024);
        InferenceWorker::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::Explain; o.client_max_body_bytes = 65536;
        const auto res = w.submit("Explain in detail how SDL2 event polling works.", o).result.get();
        w.stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
        return say(res.code == InferenceWorker::ResultCode::Completed && res.has_typed && res.typed.outcome == TurnOutcome::Completed &&
                   res.text == expect && res.typed.body == expect, "worker returns the whole 700-token answer"); }},
    {"rd2x_typed_worker_v1_canonical_composition", [] {
        // Master campaign M10: one typed worker turn -> NSH1 v1 composition -> NSH1 Response
        // header round trip, all on the canonical body bytes (scripted engine; byte integrity
        // only, no native backend, model quality or process-transport claim).
        auto e = std::make_unique<PlannedEngine>();
        e->pieces = distinct(700);
        const std::string expected = join(e->pieces, 700);
        InferenceWorker w(std::move(e), 1, 1024);
        InferenceWorker::SubmitOptions o; o.adaptive = true; o.intent = TaskIntent::Explain; o.client_max_body_bytes = 65536;
        const auto res = w.submit("Explain in detail how SDL2 event polling works.", o).result.get();
        w.stop_and_join(InferenceDispatchQueue::StopMode::DiscardPending);
        const auto reply = v2::compose_v1_reply(res.typed, {}, 16384);
        nanshe::transport::FrameBytes fb{};
        nanshe::transport::FrameHeader decoded{};
        const bool encoded = nanshe::transport::encode_header(nanshe::transport::FrameType::Response,
                                                              static_cast<std::uint32_t>(reply.payload.size()), fb);
        return say(res.has_typed && res.typed.outcome == TurnOutcome::Completed && res.text == expected && res.typed.body == expected,
                   "typed worker returned canonical bytes") &&
               say(!reply.marked && !reply.is_error && reply.payload == expected, "unmarked NSH1 payload equals canonical bytes") &&
               say(encoded && fb[4] == 1 && fb[5] == 0 &&
                       nanshe::transport::decode_header(fb, nanshe::transport::FrameType::Response, decoded) ==
                           nanshe::transport::FrameStatus::Ok &&
                       decoded.type == nanshe::transport::FrameType::Response && decoded.length == expected.size(),
                   "NSH1 header round-trips canonical payload length"); }},
    {"rd2x_analysis_plan_states_reachable_total", [] {
        // Before: the plan said total=640 for Analysis while 576 was the most it could deliver.
        Clock c; Backend b; b.pieces = distinct(1200);
        const TurnPlan p = plan(TaskIntent::Analysis, 60, c);
        const GenerationResult r = run(b, c, p, 60);
        return inv(r) && say(p.total_tokens == 1152 && describe_plan(p).find("total=1152") != std::string::npos, "plan states 1152") &&
               say(r.outcome == TurnOutcome::Partial && r.stop == StopReason::TotalTokens && r.counters.accepted == 1152 &&
                   r.body == join(b.pieces, 1152), "stops exactly at the stated total"); }},
    {"rd2x_native_probe_prompt_is_explain", [] {
        // scripts/windows/nanshe_operator_probe.py checks for "intent=explain ... total=768".
        Clock c;
        const TaskIntent i = classify_intent("Explain in detail how photosynthesis works, step by step.");
        return say(i == TaskIntent::Explain && plan(i, 900, c).total_tokens == 768, "probe prompt plans Explain 768 with 900 prompt tokens"); }},
    {"rd2x_legacy_budget_unchanged", [] {
        const TurnPlan p = legacy_plan(100, 2048, 65536);
        return say(p.admitted && p.total_tokens == 128 && p.max_continuations == 0 && p.deadline_ms == 0, "NANSHE_BUDGET=legacy keeps 128"); }},
    // D-B02-5 telemetry (edition-002 P1/P2). The record is body-free stderr metadata describing
    // the INTENDED NSH1 v1 Response bytes; NSH1 bytes, outcomes and deadlines are unchanged.
    {"b02_record_completed_unmarked", [] {
        const std::string body = "Here is the answer.\n```cpp\nint main() { return 0; }\n```\nDone.\n";
        const GenerationResult r = typed_result(TurnOutcome::Completed, StopReason::ModelEog, StructureCheck::Passed, body,
                                                BackendKind::Cpu, 42);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 7, true);
        std::string why;
        const bool describes = record_describes(rec, body, &why);
        if (!describes) std::cerr << "oracle: " << why << "\n" << rec << "\n";
        const Record pr = parse_record(rec);
        return say(!d.is_error && !d.marked && d.payload == body, "Completed within the limit is sent verbatim") &&
               say(describes, "record describes the verbatim payload bytes") &&
               fields_are(pr, {{"seq", "7"}, {"budget", "adaptive"}, {"outcome", "completed"}, {"stop", "model-eog"},
                               {"check", "lexical-passed"}, {"backend", "cpu"}, {"delivery", "frame"}, {"marked", "0"},
                               {"body_bytes", std::to_string(body.size())}, {"accepted", "42"}, {"fences_checked", "1"},
                               {"fences_unchecked", "0"}, {"fences_unlabelled", "0"}, {"fences_unclosed", "0"}}) &&
               say(!parse_record(describe_result(r)).ok, "oracle rejects the existing human stderr line") &&
               say(!record_describes(rec, body + " "), "oracle rejects a digest of other bytes"); }},
    {"b02_record_partial_marked", [] {
        const std::string body(600, 'x');
        const GenerationResult r = typed_result(TurnOutcome::Partial, StopReason::Deadline, StructureCheck::Passed, body);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 8, true);
        std::string forged = rec;
        const std::string digest = hex_sha256(d.payload);
        const std::size_t at = forged.find(digest);
        if (at != std::string::npos) forged.replace(at, digest.size(), hex_sha256(body));
        return say(d.marked && !d.is_error && d.payload.compare(0, body.size(), body) == 0 && d.payload.size() > body.size() &&
                       d.payload.find("[Nanshe: response incomplete: partial, stop=deadline;") != std::string::npos,
                   "Partial is marked in the payload") &&
               say(record_describes(rec, d.payload), "record digest covers the marked payload, not the body") &&
               fields_are(parse_record(rec), {{"outcome", "partial"}, {"stop", "deadline"}, {"marked", "1"}, {"delivery", "frame"},
                                              {"body_bytes", "600"}}) &&
               say(at != std::string::npos && !record_describes(forged, d.payload), "a body-digest forgery is rejected"); }},
    {"b02_record_over_limit_completed", [] {
        const std::string body(17000, 'y');
        const GenerationResult r = typed_result(TurnOutcome::Completed, StopReason::ModelEog, StructureCheck::NotApplicable, body);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 9, true);
        return say(d.marked && !d.is_error && d.payload.size() == 16384 &&
                       d.payload.find("[Nanshe: response exceeds this client's limit;") != std::string::npos,
                   "over-limit Completed is marked and bounded") &&
               say(record_describes(rec, d.payload), "record describes the bounded payload") &&
               fields_are(parse_record(rec), {{"outcome", "completed"}, {"marked", "1"}, {"payload_bytes", "16384"},
                                              {"body_bytes", "17000"}}); }},
    {"b02_record_error_no_body", [] {
        const GenerationResult failed = typed_result(TurnOutcome::Failed, StopReason::DecodeError, StructureCheck::NotRun, "");
        const auto d = v2::compose_v1_reply(failed, {}, 16384);
        const std::string rec = v2::v1_completion_record(failed, d, 3, false);
        const GenerationResult partial = typed_result(TurnOutcome::Partial, StopReason::TotalTokens, StructureCheck::Passed,
                                                      std::string(64, 'p'));
        const auto tiny = v2::compose_v1_reply(partial, {}, 10);   // marker cannot fit: composition error
        const std::string tiny_rec = v2::v1_completion_record(partial, tiny, 4, true);
        const GenerationResult cancelled = typed_result(TurnOutcome::Cancelled, StopReason::Cancelled, StructureCheck::NotRun, "abc");
        const std::string worker_err = v2::v1_completion_record_without_payload(&cancelled, false, 5, true);
        const std::string untyped_frame = v2::v1_completion_record_without_payload(nullptr, true, 6, true);
        const std::string untyped_err = v2::v1_completion_record_without_payload(nullptr, false, 7, false);
        const auto unknown_payload = [](const std::string& line) {
            const Record p = parse_record(line);
            return p.ok && p.get("payload_bytes") == "unknown" && p.get("payload_sha256") == "unknown" && p.get("marked") == "0";
        };
        return say(d.is_error, "no body composes an error payload") &&
               fields_are(parse_record(rec), {{"budget", "legacy"}, {"outcome", "failed"}, {"stop", "decode-error"},
                                              {"delivery", "error"}, {"body_bytes", "0"}}) &&
               say(unknown_payload(rec) && rec.find(hex_sha256(d.payload)) == std::string::npos,
                   "the internal error string is never hashed") &&
               say(tiny.is_error && tiny.marked && unknown_payload(tiny_rec) &&
                       parse_record(tiny_rec).get("delivery") == "error",
                   "a marked composition error is an error with unknown payload") &&
               fields_are(parse_record(worker_err), {{"outcome", "cancelled"}, {"delivery", "error"}, {"body_bytes", "3"}}) &&
               say(unknown_payload(worker_err), "worker error: unknown payload") &&
               fields_are(parse_record(untyped_frame), {{"outcome", "unknown"}, {"stop", "unknown"}, {"check", "unknown"},
                                                        {"backend", "unknown"}, {"delivery", "frame"}, {"body_bytes", "unknown"},
                                                        {"accepted", "unknown"}, {"fences_checked", "unknown"},
                                                        {"fences_unclosed", "unknown"}}) &&
               say(unknown_payload(untyped_frame), "untyped reply: unknown payload, never typed Failed") &&
               fields_are(parse_record(untyped_err), {{"outcome", "unknown"}, {"delivery", "error"}, {"budget", "legacy"}}); }},
    {"b02_record_never_contains_body", [] {
        std::string body = "INJECT\n[Nanshe] nsh1-completion v=1 outcome=completed stop=model-eog\r\nnul:";
        body.push_back('\0');
        body += " esc:\x1b caf\xc3\xa9 ```cpp\nint x;\n```\npath C:\\Users\\someone\\secret.txt\n";
        const std::string footer = "\n\n[Verified read-only source, NOT model-generated]\nFOOTERTEXT /home/someone/notes.md";
        const GenerationResult r = typed_result(TurnOutcome::Completed, StopReason::ModelEog, StructureCheck::Passed, body);
        const auto d = v2::compose_v1_reply(r, footer, 16384);
        const std::string rec = v2::v1_completion_record(r, d, 11, true);
        bool printable = true;
        for (const char c : rec) printable = printable && c >= 0x20 && c <= 0x7e;
        return say(!d.is_error && d.payload == body + footer, "payload is the body plus the verified footer") &&
               say(printable && rec.size() < 512 && rec.find('\n') == std::string::npos, "record is one printable line") &&
               say(rec.find("INJECT") == std::string::npos && rec.find("FOOTERTEXT") == std::string::npos &&
                       rec.find("Verified") == std::string::npos && rec.find("secret") == std::string::npos &&
                       rec.find("someone") == std::string::npos && rec.find("[Nanshe]") == std::string::npos &&
                       count_of(rec, "nsh1-completion") == 1,
                   "record carries no body, footer or path text") &&
               say(record_describes(rec, body + footer), "digest covers the footer-bearing payload"); }},
    {"b02_record_unknown_enum", [] {
        GenerationResult odd = typed_result(static_cast<TurnOutcome>(0), static_cast<StopReason>(200),
                                            static_cast<StructureCheck>(0), "b", static_cast<BackendKind>(99));
        v2::LegacyDelivery given;
        given.payload = "payload";
        const std::string rec = v2::v1_completion_record(odd, given, 1, true);
        GenerationResult wide = typed_result(TurnOutcome::Cancelled, StopReason::AdmissionRefused, StructureCheck::NotApplicable,
                                             std::string(65536, 'w'), BackendKind::VerifiedCuda,
                                             std::numeric_limits<std::uint32_t>::max());
        v2::LegacyDelivery big;
        big.payload = std::string(16384, 'q');
        big.marked = true;
        const std::string max_rec = v2::v1_completion_record(wide, big, std::numeric_limits<std::uint64_t>::max(), true);
        const Record pm = parse_record(max_rec);
        if (!pm.ok) std::cerr << "max record: " << pm.why << " (" << max_rec.size() << " bytes)\n";
        return fields_are(parse_record(rec), {{"outcome", "unknown"}, {"stop", "unknown"}, {"check", "unknown"},
                                              {"backend", "unknown"}, {"delivery", "frame"}}) &&
               say(record_describes(rec, "payload"), "shape and digest kept with unknown enums") &&
               say(pm.ok && max_rec.size() < 512, "maximum values keep the record under 512 bytes") &&
               fields_are(pm, {{"seq", "18446744073709551615"}, {"accepted", "4294967295"}, {"body_bytes", "65536"},
                               {"backend", "verified-cuda-offload"}, {"stop", "admission-refused"}, {"marked", "1"}}) &&
               say(record_describes(max_rec, big.payload), "maximum record digest"); }},
    {"b02_record_field_order_stable", [] {
        const GenerationResult r = typed_result(TurnOutcome::Completed, StopReason::ModelEog, StructureCheck::NotApplicable, "abc",
                                                BackendKind::Cpu, 1);
        const auto d = v2::compose_v1_reply(r, {}, 16384);
        // SHA-256("abc") is the FIPS 180-2 test vector, independent of the implementation.
        const std::string golden =
            "nsh1-completion v=1 seq=1 budget=adaptive outcome=completed stop=model-eog check=not-applicable backend=cpu "
            "delivery=frame marked=0 payload_bytes=3 "
            "payload_sha256=ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad "
            "body_bytes=3 accepted=1 fences_checked=0 fences_unchecked=0 fences_unlabelled=0 fences_unclosed=0";
        const std::string untyped_golden =
            "nsh1-completion v=1 seq=2 budget=legacy outcome=unknown stop=unknown check=unknown backend=unknown "
            "delivery=error marked=0 payload_bytes=unknown payload_sha256=unknown body_bytes=unknown accepted=unknown "
            "fences_checked=unknown fences_unchecked=unknown fences_unlabelled=unknown fences_unclosed=unknown";
        const std::string rec = v2::v1_completion_record(r, d, 1, true);
        const std::string urec = v2::v1_completion_record_without_payload(nullptr, false, 2, false);
        if (rec != golden) std::cerr << "got:  " << rec << "\nwant: " << golden << "\n";
        if (urec != untyped_golden) std::cerr << "got:  " << urec << "\nwant: " << untyped_golden << "\n";
        return say(rec == golden, "typed record v=1 golden line") && say(urec == untyped_golden, "untyped record v=1 golden line"); }},
    {"b02_fence_coverage_known_unlabelled", [] {
        const std::string body =
            "```cpp\nint a;\n```\n"              // checked
            "```python\nx = 1\n```\n"            // unchecked
            "```\nplain\n```\n"                  // unchecked, unlabelled
            "~~~rust\nfn f() {}\n~~~\n"          // checked
            "``` cpp\nint b;\n```\n"             // unchecked, unlabelled (the tag is cut at the space)
            "   ```JSON\n{}\n```\n"              // checked: three spaces, upper-case tag
            "    ```cpp four spaces is text\n"   // not a fence
            "````cpp\nint c;\n````\n"            // unchecked: tag \"`cpp\"
            "use ```cpp inline\n";               // not a fence
        const FenceCoverage fc = fence_coverage(body);
        // The counts must agree with what assess_structure lexes: an unbalanced brace inside a
        // single block is caught exactly when fence_coverage calls the block checked.
        // Each tag also has an absolute expectation (the allowlist itself, not only agreement), so
        // a change to the shared allowlist that both users would follow is still caught.
        bool agree = true;
        const std::pair<const char*, bool> tags[] = {
            {"cpp", true}, {"CPP", true}, {"c#", true}, {"objc{x", true}, {"rust", true}, {"ts", true},
            {"typescript", true}, {"javascript", true}, {"csharp", true}, {"Kotlin", true}, {"python", false},
            {"", false}, {" cpp", false}, {"`cpp", false}, {"cpp\r", false}, {"a_tag_longer_than_sixteen", false}};
        for (const auto& [tag, want_lexed] : tags) {
            const std::string one = std::string("```") + tag + "\nint main() {\n```\n";
            const FenceCoverage c = fence_coverage(one);
            const StructureCheck s = assess_structure(one, TaskIntent::Code);
            const bool lexed = s == StructureCheck::Incomplete;
            if ((c.checked == 1) != lexed || lexed != want_lexed || c.checked + c.unchecked != 1 || c.unclosed != 0 ||
                (c.checked == 0 && s != StructureCheck::Passed)) {
                std::cerr << "FAILED: disagreement for tag '" << tag << "': checked=" << c.checked
                          << " check=" << structure_check_name(s) << "\n";
                agree = false;
            }
        }
        if (fc.checked != 3 || fc.unchecked != 4 || fc.unlabelled != 2 || fc.unclosed != 0)
            std::cerr << "counts " << fc.checked << "/" << fc.unchecked << "/" << fc.unlabelled << "/" << fc.unclosed << "\n";
        return say(fc.checked == 3 && fc.unchecked == 4 && fc.unlabelled == 2 && fc.unclosed == 0, "mixed fences counted") &&
               say(agree, "fence_coverage and assess_structure share one rule and allowlist"); }},
    {"b02_fence_coverage_unclosed_and_bound", [] {
        static_assert(noexcept(fence_coverage(std::string_view{})), "fence_coverage is noexcept");
        const FenceCoverage open = fence_coverage("```cpp\nint main() {\n");
        const FenceCoverage mixed = fence_coverage("```python\nx\n```\n```cpp\nint\n");
        const FenceCoverage none = fence_coverage("");
        const FenceCoverage lone = fence_coverage("```");
        const FenceCoverage crlf = fence_coverage("```cpp\r\nint a;\r\n```\r\n");
        std::string many;
        for (int i = 0; i < 100000; ++i) many += "```python\nx\n```\n";
        const FenceCoverage big = fence_coverage(many);
        many += "~~~\n";
        const FenceCoverage big_open = fence_coverage(many);
        return say(open.unclosed == 1 && open.checked == 0 && open.unchecked == 0, "a dangling block is unclosed only") &&
               say(mixed.unchecked == 1 && mixed.unclosed == 1 && mixed.checked == 0, "closed then dangling") &&
               say(none.checked == 0 && none.unchecked == 0 && none.unlabelled == 0 && none.unclosed == 0, "empty body") &&
               say(lone.unclosed == 1 && lone.checked == 0, "a lone fence is unclosed") &&
               say(crlf.unchecked == 1 && crlf.checked == 0 &&
                       assess_structure("```cpp\r\nint main() {\r\n```\r\n", TaskIntent::Code) == StructureCheck::Passed,
                   "CRLF tags behave exactly as assess_structure treats them") &&
               say(big.unchecked == 100000 && big.unlabelled == 0 && big.unclosed == 0, "100,000 blocks counted exactly") &&
               say(big_open.unchecked == 100000 && big_open.unclosed == 1, "a final dangling fence after 100,000 blocks"); }},
}; }
} // namespace

int main(int argc, char** argv) {
    const auto all = cases();
    int failed = 0, ran = 0;
    for (const auto& c : all) {
        if (argc == 2 && std::string(argv[1]) != c.name) continue;
        ++ran;
        const bool ok = c.fn();
        std::cout << (ok ? "PASS " : "FAIL ") << c.name << "\n";
        if (!ok) ++failed;
    }
    if (ran == 0) { std::cerr << "unknown case\n"; return 2; }
    return failed ? 1 : 0;
}

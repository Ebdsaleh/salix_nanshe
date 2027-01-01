// Adaptive inference portable gate (DOT acceptance matrix A01-A08, A10-A12 where portable).
// Scripted token backend + fake clock: NO model, OS sampling, socket or VCCC. These prove the
// loop/policy/codec logic; real-model, native, CUDA and VCCC behaviour are separate gates.
#include <core/ConversationHistory.h>
#include <core/GenerationOutcome.h>
#include <core/GenerationTurn.h>
#include <core/InferencePlanner.h>
#include <core/InferenceWorker.h>
#include <core/ITypedEngine.h>
#include <core/ResourceGovernor.h>
#include <datapacket/Sha256.h>
#include <transport/FrameProtocol.h>
#include <transport/FrameProtocolV2.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <functional>
#include <iostream>
#include <string>
#include <vector>
using namespace nanshe::core;
namespace v2 = nanshe::transport::v2;

namespace {
constexpr std::int32_t EOG = 0;

struct FakeClock final : IMonoClock {
    std::uint64_t t = 1000;
    std::uint64_t now_ms() const override { return t; }
};

// Plays a scripted list of pieces. Token id i+1 = pieces[i]; after the list: EOG (or loop).
struct ScriptBackend final : ITokenBackend {
    std::vector<std::string> pieces;
    bool eog_at_end = true;
    bool loop = false;                 // repeat the script forever (repetition tests)
    std::size_t next = 0;
    int fail_sample_at = -1;           // sample index that fails
    int fail_decode_at = -1;           // decode index that fails
    int invalid_piece_at = -1;
    std::vector<std::uint32_t> decoded_positions;
    std::vector<std::int32_t> decoded_tokens;
    int samples = 0;
    FakeClock* clock = nullptr;
    std::uint64_t ms_per_token = 0;
    bool sample(std::int32_t& token) override {
        if (fail_sample_at >= 0 && samples == fail_sample_at) return false;
        ++samples;
        if (clock) clock->t += ms_per_token;
        if (next >= pieces.size()) {
            if (loop && !pieces.empty()) next = 0;
            else { token = eog_at_end ? EOG : static_cast<std::int32_t>(pieces.size()); return true; }
        }
        token = static_cast<std::int32_t>(++next);
        return true;
    }
    bool end_of_generation(std::int32_t t) const override { return t == EOG; }
    bool piece(std::int32_t t, std::string& out) override {
        if (invalid_piece_at >= 0 && t == invalid_piece_at + 1) return false;
        out = (t >= 1 && static_cast<std::size_t>(t) <= pieces.size()) ? pieces[static_cast<std::size_t>(t) - 1] : std::string("x");
        return true;
    }
    bool decode(std::int32_t t, std::uint32_t pos) override {
        if (fail_decode_at >= 0 && static_cast<int>(decoded_tokens.size()) == fail_decode_at) return false;
        decoded_positions.push_back(pos);
        decoded_tokens.push_back(t);
        return true;
    }
};
// Typed fake engine for the worker seam (A05/A11).
struct TypedFake final : IEngine, ITypedEngine {
    enum class Mode { Partial, WaitCancel } mode = Mode::Partial;
    bool load_model_asset(const std::string&) override { return true; }
    void unload_model_asset() override {}
    std::string predict_next_sequence(const std::string&) override { return "legacy-path-must-not-run"; }
    std::size_t get_memory_footprint() const override { return 0; }
    void clear_compute_state() override {}
    TypedTurnOptions seen{};
    GenerationResult generate_turn(std::string_view, const TypedTurnOptions& options) override {
        seen = options;
        const std::atomic<bool>* cancel = options.cancel;
        GenerationResult r;
        r.backend = BackendKind::Mock;
        if (mode == Mode::WaitCancel) {
            for (int i = 0; i < 500 && !(cancel && cancel->load()); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            r.outcome = TurnOutcome::Cancelled; r.stop = StopReason::Cancelled; r.body = "pre"; r.counters.sampled = 1; r.counters.accepted = 1;
            r.counters.emitted = 1; r.counters.body_bytes = 3;
            return r;
        }
        r.outcome = TurnOutcome::Partial; r.stop = StopReason::TotalTokens; r.check = StructureCheck::NotApplicable;
        r.body = "capped answer"; r.counters.sampled = 128; r.counters.accepted = 128; r.counters.emitted = 128; r.counters.body_bytes = r.body.size();
        return r;
    }
};
std::vector<std::string> counting(std::size_t n) {         // distinct pieces: no repeated slice
    std::vector<std::string> out;
    for (std::size_t i = 0; i < n; ++i) out.push_back(std::to_string(i) + " ");
    return out;
}
std::vector<std::string> chunk(const std::string& s, std::size_t n) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < s.size(); i += n) out.push_back(s.substr(i, n));
    return out;
}
GenerationResult run(ScriptBackend& b, FakeClock& c, TurnLimits lim, ContinuationPlan plan, TaskIntent intent = TaskIntent::QuickChat,
                     std::uint32_t prompt = 10, std::uint32_t ctx = 2048, const std::atomic<bool>* cancel = nullptr,
                     const std::function<bool()>* pressure = nullptr) {
    GenerationTurn turn(b, c, prompt, ctx, lim);
    return run_generation_turn(turn, plan, intent, BackendKind::Mock, cancel, pressure);
}
bool inv(const GenerationResult& r) {
    std::string why;
    if (!result_invariants_hold(r, &why)) { std::cerr << "invariant: " << why << " | " << describe_result(r) << "\n"; return false; }
    return true;
}
// Every decode is at the next contiguous position starting at the prompt length, once.
bool contiguous(const ScriptBackend& b, std::uint32_t prompt) {
    for (std::size_t i = 0; i < b.decoded_positions.size(); ++i) if (b.decoded_positions[i] != prompt + i) return false;
    return true;
}

const std::string kSdl =
    "```cpp\n#include <SDL2/SDL.h>\n#include <cstdio>\n\nint main(int argc, char* argv[]) {\n"
    "    if (SDL_Init(SDL_INIT_VIDEO) != 0) {\n        printf(\"SDL_Init failed: %s\\n\", SDL_GetError());\n        return 1;\n    }\n"
    "    SDL_Window* w = SDL_CreateWindow(\"Nanshe \xC3\xA9t\xC3\xA9 \xE2\x9C\x93\", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640, 480, 0);\n"
    "    if (!w) { printf(\"SDL_CreateWindow failed: %s\\n\", SDL_GetError()); SDL_Quit(); return 1; }\n"
    "    SDL_Event e; bool running = true;\n    while (running) {\n        while (SDL_PollEvent(&e)) { if (e.type == SDL_QUIT) running = false; }\n"
    "        SDL_Delay(16);\n    }\n    SDL_DestroyWindow(w);\n    SDL_Quit();\n    return 0;\n}\n// END-OF-FIXTURE\n```\n";

using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };
std::vector<Case> cases() { return {
    // ---- A02 honest stopping ---------------------------------------------------------
    {"a02_eog_before_cap_completed", [] {
        FakeClock c; ScriptBackend b; b.pieces = {"Hel", "lo", " there"};
        auto r = run(b, c, {128, 65536, 0}, {128, 128, 0});
        return inv(r) && r.outcome == TurnOutcome::Completed && r.stop == StopReason::ModelEog && r.body == "Hello there" &&
               r.counters.sampled == 4 && r.counters.accepted == 3 && r.counters.emitted == 3 && r.counters.slices == 1 &&
               b.decoded_tokens.size() == 3 && contiguous(b, 10) && r.check == StructureCheck::NotApplicable; }},
    {"a02_cap_without_eog_partial_total_tokens", [] {
        FakeClock c; ScriptBackend b; b.pieces = chunk(std::string(400, 'a'), 2);
        auto r = run(b, c, {128, 65536, 0}, {128, 128, 0});
        // legacy-equivalent: 128 accepted, the last capped token is NOT decoded
        return inv(r) && r.outcome == TurnOutcome::Partial && r.stop == StopReason::TotalTokens && r.counters.accepted == 128 &&
               r.counters.sampled == 128 && r.body.size() == 256 && b.decoded_tokens.size() == 127 && contiguous(b, 10); }},
    {"a02_context_limit_partial", [] {
        FakeClock c; ScriptBackend b; b.pieces = chunk(std::string(100, 'z'), 1);
        auto r = run(b, c, {128, 65536, 0}, {128, 128, 0}, TaskIntent::QuickChat, 10, 20);
        return inv(r) && r.outcome == TurnOutcome::Partial && r.stop == StopReason::Context && r.counters.accepted <= 10 &&
               b.decoded_positions.back() == 19; }},
    {"a02_empty_eog_failed", [] {
        FakeClock c; ScriptBackend b;
        auto r = run(b, c, {128, 65536, 0}, {128, 128, 0});
        return inv(r) && r.outcome == TurnOutcome::Failed && r.stop == StopReason::ModelEog && r.diagnostic == DiagnosticCode::EmptyOutput &&
               r.body.empty() && r.counters.sampled == 1; }},
    {"a02_mid_decode_failure_partial_prefix", [] {
        FakeClock c; ScriptBackend b; b.pieces = {"ab", "cd", "ef", "gh"}; b.fail_decode_at = 2;
        auto r = run(b, c, {128, 65536, 0}, {128, 128, 0});
        return inv(r) && r.outcome == TurnOutcome::Partial && r.stop == StopReason::DecodeError && r.body == "abcdef"; }},
    {"a02_sample_failure_failed", [] {
        FakeClock c; ScriptBackend b; b.pieces = {"ab"}; b.fail_sample_at = 0;
        auto r = run(b, c, {128, 65536, 0}, {128, 128, 0});
        return inv(r) && r.outcome == TurnOutcome::Failed && r.stop == StopReason::DecodeError && r.counters.sampled == 0; }},
    {"a02_invalid_utf8_clean_abort", [] {
        FakeClock c; ScriptBackend b; b.pieces = {"ok ", "\xC3\x28", "more"};
        auto r = run(b, c, {128, 65536, 0}, {128, 128, 0});
        return inv(r) && r.outcome == TurnOutcome::Failed && r.stop == StopReason::InvalidOutput && r.body.empty(); }},
    {"a02_invalid_token_clean_abort", [] {
        FakeClock c; ScriptBackend b; b.pieces = {"ok", "bad"}; b.invalid_piece_at = 1;
        auto r = run(b, c, {128, 65536, 0}, {128, 128, 0});
        return inv(r) && r.outcome == TurnOutcome::Failed && r.stop == StopReason::InvalidOutput; }},
    {"a02_split_utf8_committed_exactly", [] {
        FakeClock c; ScriptBackend b; b.pieces = {"caf", "\xC3", "\xA9 \xE2\x9C", "\x93!"};
        auto r = run(b, c, {128, 65536, 0}, {128, 128, 0});
        return inv(r) && r.outcome == TurnOutcome::Completed && r.body == "caf\xC3\xA9 \xE2\x9C\x93!" && r.counters.emitted == 4; }},
    {"a02_torn_utf8_at_cap_withheld", [] {
        FakeClock c; ScriptBackend b; b.pieces = {"ab", "\xE2\x9C"};
        auto r = run(b, c, {2, 65536, 0}, {2, 2, 0});
        return inv(r) && r.outcome == TurnOutcome::Partial && r.body == "ab" && r.counters.dropped_incomplete_bytes == 2 &&
               r.counters.emitted == 1 && r.counters.accepted == 2; }},
    {"a02_output_bytes_cap_on_code_point_boundary", [] {
        FakeClock c; ScriptBackend b; b.pieces = {"aaaa", "\xC3\xA9\xC3\xA9", "zz"};
        auto r = run(b, c, {128, 7, 0}, {128, 128, 0});
        return inv(r) && r.outcome == TurnOutcome::Partial && r.stop == StopReason::OutputBytes && r.body == "aaaa\xC3\xA9"; }},
    {"a02_deadline_partial", [] {
        FakeClock c; ScriptBackend b; b.pieces = chunk(std::string(200, 'q'), 1); b.clock = &c; b.ms_per_token = 10;
        auto r = run(b, c, {128, 65536, c.t + 205}, {128, 128, 0});
        return inv(r) && r.outcome == TurnOutcome::Partial && r.stop == StopReason::Deadline && r.counters.accepted >= 19 && r.counters.accepted <= 21; }},
    {"a02_eog_with_incomplete_code_is_partial", [] {
        FakeClock c; ScriptBackend b; b.pieces = chunk("```cpp\nint main() {\n    printf(\"SDL", 3);
        auto r = run(b, c, {768, 65536, 0}, {256, 256, 2}, TaskIntent::Code);
        return inv(r) && r.outcome == TurnOutcome::Partial && r.stop == StopReason::ModelEog && r.check == StructureCheck::Incomplete; }},
    // ---- A03 same-turn continuation ----------------------------------------------------
    {"a03_continuation_completes_exactly", [] {
        FakeClock c; ScriptBackend b; b.pieces = chunk(kSdl, 4);       // ~230 tokens
        auto r = run(b, c, {768, 65536, 0}, {60, 60, 2}, TaskIntent::Code);
        return inv(r) && r.outcome == TurnOutcome::Completed && r.body == kSdl && r.check == StructureCheck::Passed &&
               r.counters.slices == 3 && r.counters.accepted == b.pieces.size() && r.counters.sampled == b.pieces.size() + 1 &&
               b.decoded_tokens.size() == b.pieces.size() && contiguous(b, 10) && r.continuation_declined == StopReason::None; }},
    {"a03_slice_boundary_token_decoded_once", [] {
        FakeClock c; ScriptBackend b; b.pieces = counting(300);
        auto r = run(b, c, {300, 65536, 0}, {100, 100, 2});
        std::vector<std::int32_t> t = b.decoded_tokens;
        for (std::size_t i = 0; i < t.size(); ++i) if (t[i] != static_cast<std::int32_t>(i + 1)) return false;
        return inv(r) && r.counters.accepted == 300 && t.size() == 299 && contiguous(b, 10) && r.stop == StopReason::TotalTokens; }},
    {"a03_max_continuations_bounded", [] {
        FakeClock c; ScriptBackend b; b.pieces = counting(1000);
        auto r = run(b, c, {768, 65536, 0}, {100, 100, 2}, TaskIntent::QuickChat);
        return inv(r) && r.counters.slices == 3 && r.counters.accepted == 300 && r.outcome == TurnOutcome::Partial &&
               r.stop == StopReason::TotalTokens && r.continuation_declined == StopReason::TotalTokens; }},
    {"a03_no_continuation_after_eog", [] {
        FakeClock c; ScriptBackend b; b.pieces = {"done"};
        auto r = run(b, c, {768, 65536, 0}, {100, 100, 2});
        return inv(r) && r.counters.slices == 1 && r.outcome == TurnOutcome::Completed; }},
    {"a03_no_continuation_at_deadline", [] {
        FakeClock c; ScriptBackend b; b.pieces = chunk(std::string(500, 'd'), 1); b.clock = &c; b.ms_per_token = 1;
        auto r = run(b, c, {768, 65536, c.t + 100}, {100, 100, 2});
        return inv(r) && r.stop == StopReason::Deadline && r.counters.slices <= 2 && r.outcome == TurnOutcome::Partial; }},
    {"a03_unproductive_repeat_declined", [] {
        FakeClock c; ScriptBackend b; b.pieces = chunk(std::string(100, 'r'), 1); b.loop = true;
        auto r = run(b, c, {768, 65536, 0}, {100, 100, 5});
        return inv(r) && r.counters.slices == 2 && r.continuation_declined == StopReason::StepBudget && r.outcome == TurnOutcome::Partial; }},
    {"a03_empty_slice_declined", [] {
        FakeClock c; ScriptBackend b; b.pieces = std::vector<std::string>(250, std::string());
        auto r = run(b, c, {768, 65536, 0}, {100, 100, 2});
        return inv(r) && r.counters.slices == 1 && r.outcome == TurnOutcome::Failed && r.continuation_declined == StopReason::StepBudget; }},
    // ---- A05 cancellation / pressure -----------------------------------------------------
    {"a05_cancel_before_first_sample", [] {
        FakeClock c; ScriptBackend b; b.pieces = {"x"};
        std::atomic<bool> cancel{true};
        auto r = run(b, c, {128, 65536, 0}, {128, 128, 0}, TaskIntent::QuickChat, 10, 2048, &cancel);
        return inv(r) && r.outcome == TurnOutcome::Cancelled && r.counters.sampled == 0 && b.samples == 0; }},
    {"a05_cancel_at_continuation_gate", [] {
        FakeClock c; ScriptBackend b; b.pieces = chunk(std::string(400, 'c'), 1);
        std::atomic<bool> cancel{false};
        GenerationTurn turn(b, c, 10, 2048, {768, 65536, 0});
        const StopReason s1 = turn.advance(100, &cancel);
        cancel.store(true);
        StopReason why; const bool can = turn.continuable(why);
        const StopReason s2 = turn.advance(100, &cancel);
        auto r = turn.finalize(s2, StopReason::None, TaskIntent::QuickChat, BackendKind::Mock);
        return s1 == StopReason::StepBudget && can && s2 == StopReason::Cancelled && inv(r) && r.outcome == TurnOutcome::Cancelled &&
               r.body.size() == 100 && r.counters.accepted == 100; }},
    {"a05_pressure_stops_cooperatively", [] {
        FakeClock c; ScriptBackend b; b.pieces = chunk(std::string(300, 'p'), 1);
        int calls = 0;
        std::function<bool()> pressure = [&calls] { return ++calls > 50; };
        auto r = run(b, c, {768, 65536, 0}, {100, 100, 2}, TaskIntent::QuickChat, 10, 2048, nullptr, &pressure);
        return inv(r) && r.stop == StopReason::ResourcePressure && r.outcome == TurnOutcome::Partial && r.counters.accepted == 50; }},
    // ---- structure checks -------------------------------------------------------------------
    {"structure_checks", [] {
        return assess_structure("plain prose", TaskIntent::QuickChat) == StructureCheck::NotApplicable &&
               assess_structure("int main(){}", TaskIntent::Code) == StructureCheck::NotRun &&
               assess_structure(kSdl, TaskIntent::Code) == StructureCheck::Passed &&
               assess_structure("```cpp\nint f() { return 1;\n```\n", TaskIntent::Code) == StructureCheck::Incomplete &&
               assess_structure("```cpp\nint f() { return 1; )\n```\n", TaskIntent::Code) == StructureCheck::Invalid &&
               assess_structure("```cpp\nauto s = R\"x(a \" ) b)x\"; int a[2] = {1, 2};\n```\n", TaskIntent::Code) == StructureCheck::Passed &&
               assess_structure("```cpp\nchar c = '}'; // }\n/* { */\n```", TaskIntent::Code) == StructureCheck::Passed &&
               assess_structure("```python\ndef f(:\n```\n", TaskIntent::Code) == StructureCheck::Passed &&
               assess_structure("```\nopen fence", TaskIntent::Explain) == StructureCheck::Incomplete; }},
    {"cp08_unfenced_code_and_prose_checks", [] {
        const std::string unfenced = "#include <cstdio>\nint main() {\n    long big = 1'000'000;\n    printf(\"%ld\\n\", big);\n    return 0;\n}\n";
        const std::string cut = "#include <SDL2/SDL.h>\nint main() {\n    if (SDL_Init(0) != 0) {\n        printf(\"SDL";
        return assess_structure(unfenced, TaskIntent::Code) == StructureCheck::Passed &&
               assess_structure(cut, TaskIntent::Code) == StructureCheck::Incomplete &&
               assess_structure("I can't write that program, but here's why: it needs a display.", TaskIntent::Code) == StructureCheck::NotApplicable &&
               assess_structure("#include <cstdio>\nusing namespace std;\n", TaskIntent::Code) == StructureCheck::NotRun &&
               assess_structure("```cpp\nint x = 0x00FF'FF00; char c = 'a';\n```\n", TaskIntent::Code) == StructureCheck::Passed; }},
    {"cp08_eog_prose_answer_to_code_request_completes", [] {
        FakeClock c; ScriptBackend b; b.pieces = {"I can't ", "do that ", "without a compiler."};
        auto r = run(b, c, {768, 65536, 0}, {256, 256, 2}, TaskIntent::Code);
        return inv(r) && r.outcome == TurnOutcome::Completed && r.check == StructureCheck::NotApplicable; }},
    {"cp08_projection_closes_open_fence", [] {
        std::string body = "Here is the program:\n```cpp\n";
        for (int i = 0; i < 200; ++i) body += "int v" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
        body += "```\nDone.";
        bool ex = false;
        const std::string p = replay_projection(body, false, 1024, ex);
        std::size_t fences = 0;
        for (std::size_t at = p.find("```"); at != std::string::npos; at = p.find("```", at + 3)) ++fences;
        ConversationHistory h({4, 1024, 4096});
        return ex && p.size() <= 1024 && fences == 2 && p.find("\n```\n[reply excerpted for context: first ") != std::string::npos &&
               h.append_user("q") && h.append_assistant(p); }},
    {"cp08_legacy_plan_reports_budget", [] {
        TurnPlan p = legacy_plan(40, 2048, 65536);
        p.intent = TaskIntent::Code;
        const std::string d = describe_plan(p);
        return p.legacy && p.total_tokens == 128 && d.find("plan intent=code budget=legacy admitted=yes") == 0 &&
               describe_plan(plan_turn(PlanInput{}, PlannerPolicy{})).find("budget=legacy") == std::string::npos; }},
    {"cp08_context_note", [] {
        GenerationResult r; r.context_pairs_omitted = 2;
        GenerationResult none;
        return context_note(r).find("2 older exchanges were left out") == 0 && context_note(none).empty() &&
               describe_result(r).find("context_pairs_omitted=2") != std::string::npos; }},
    // ---- A04 / A10 replay projection -------------------------------------------------------
    {"projection_short_unchanged", [] {
        bool ex = true;
        return replay_projection("short answer", false, 1024, ex) == "short answer" && !ex; }},
    {"projection_long_excerpt_fits_history", [] {
        std::string body;
        for (int i = 0; i < 400; ++i) body += "\xC3\xA9";        // 800 bytes
        body += std::string(3000, 'w');
        bool ex = false;
        const std::string p = replay_projection(body, false, 1024, ex);
        ConversationHistory h({4, 1024, 4096});
        return ex && p.size() <= 1024 && valid_utf8(p) && p.find("[reply excerpted for context: first ") != std::string::npos &&
               p.find(" of 3800 bytes]") != std::string::npos && h.append_user("q") && h.append_assistant(p); }},
    {"projection_incomplete_marked", [] {
        bool ex = true;
        const std::string p = replay_projection("partial text", true, 1024, ex);
        return p == "partial text\n[reply incomplete]" && !ex; }},
    // ---- A01 / A04 planner ----------------------------------------------------------------
    {"a01_hi_is_cheap_quick_chat", [] {
        const TaskIntent i = classify_intent("Hi");
        PlanInput in; in.intent = i; in.input_tokens = 40; in.runtime_context = 2048; in.now_ms = 5000;
        const TurnPlan p = plan_turn(in, PlannerPolicy{});
        // RESPONSE-DELIVERY-2X-M01: QuickChat doubled to 128/256/60 s (was 64/128/30 s).
        return i == TaskIntent::QuickChat && p.admitted && p.first_tokens == 128 && p.total_tokens == 256 &&
               p.max_continuations == 1 && p.deadline_ms == 65000; }},
    {"a01_intent_classifier", [] {
        return classify_intent("Write a minimal SDL2 C++ program that opens a window") == TaskIntent::Code &&
               classify_intent("Explain how photosynthesis works") == TaskIntent::Explain &&
               classify_intent("Compare TCP and UDP") == TaskIntent::Analysis &&
               classify_intent("Thanks!") == TaskIntent::QuickChat &&
               classify_intent("anything", TaskIntent::Research) == TaskIntent::Research &&
               classify_intent("```\nx\n```") == TaskIntent::Code; }},
    {"a04_plan_code_and_near_limit", [] {
        PlanInput in; in.intent = TaskIntent::Code; in.input_tokens = 300; in.runtime_context = 2048;
        const TurnPlan p = plan_turn(in, PlannerPolicy{});
        PlanInput near = in; near.input_tokens = 2000;
        const TurnPlan q = plan_turn(near, PlannerPolicy{});
        // RESPONSE-DELIVERY-2X-M01: Code doubled to 512/1536 (was 256/768); context still binds.
        return p.admitted && p.first_tokens == 512 && p.total_tokens == 1536 && p.max_continuations == 2 &&
               q.admitted && q.total_tokens == 32 && q.first_tokens == 32 && q.max_continuations == 0; }},
    {"a04_zero_room_refused", [] {
        PlanInput in; in.intent = TaskIntent::Code; in.input_tokens = 2040; in.runtime_context = 2048;
        const TurnPlan p = plan_turn(in, PlannerPolicy{});
        return !p.admitted && p.failure == InferenceFailureCode::ContextLimit; }},
    {"a04_ceilings_bind", [] {
        PlanInput in; in.intent = TaskIntent::Code; in.input_tokens = 100; in.runtime_context = 4096; in.supported_context = 1024;
        in.client_max_body_bytes = 16384; in.resource_token_ceiling = 200; in.now_ms = 0; in.client_deadline_ms = 50000;
        const TurnPlan p = plan_turn(in, PlannerPolicy{});
        return p.admitted && p.context_tokens == 1024 && p.total_tokens == 200 && p.max_body_bytes == 16384 && p.deadline_ms == 50000; }},
    {"legacy_plan_semantics", [] {
        const TurnPlan ok = legacy_plan(1919, 2048, 65536);
        const TurnPlan no = legacy_plan(1920, 2048, 65536);
        return ok.admitted && ok.total_tokens == 128 && ok.max_continuations == 0 && !no.admitted; }},
    // ---- A06 / A07 governor (mocked capability samples) --------------------------------------
    {"a06_thread_targets", [] {
        ResourcePolicy p; CapSample s;
        const std::uint32_t unknown = target_threads(s, p);
        s.cpu_threads = 16; const std::uint32_t big = target_threads(s, p);
        s.cpu_threads = 4; const std::uint32_t pi = target_threads(s, p);
        s.cpu_threads = 2; const std::uint32_t two = target_threads(s, p);
        ResourcePolicy off; off.thread_ceiling = 0;
        return unknown == 1 && big == 4 && pi == 2 && two == 1 && target_threads(s, off) == 0; }},
    {"a06_reserves_and_room", [] {
        ResourcePolicy p; CapSample s; s.sampled_at_ms = 1000; s.ram_total = 8ull << 30; s.ram_available = 3ull << 30;
        const auto room = ram_room(s, p, 0, 0, 1500);
        CapSample small; small.sampled_at_ms = 1000; small.ram_total = 1ull << 30; small.ram_available = 600ull << 20;
        const auto r2 = ram_room(small, p, 0, 100ull << 20, 1500);
        return ram_reserve(s, p) == ((8ull << 30) / 100 * 20 + ((8ull << 30) % 100 * 20 + 99) / 100) && room &&
               *room == (3ull << 30) - ram_reserve(s, p) && ram_reserve(small, p) == (256ull << 20) && r2 && *r2 == (244ull << 20); }},
    {"a06_stale_or_unknown_is_not_headroom", [] {
        ResourcePolicy p; CapSample s; s.sampled_at_ms = 1000; s.ram_available = 8ull << 30;
        CapSample unknown; unknown.sampled_at_ms = 1000;
        return !ram_room(s, p, 0, 0, 3001).has_value() && !ram_room(unknown, p, 0, 0, 1000).has_value() && !memory_pressure(unknown, p, 1000); }},
    {"a06_model_does_not_fit_refused_before_load", [] {
        ResourcePolicy p; CapSample s; s.sampled_at_ms = 0; s.ram_total = 4ull << 30; s.ram_available = 1ull << 30; s.cpu_threads = 4;
        ModelFootprint f; f.file_bytes = 2ull << 30; f.kv_bytes = 900ull << 20; f.scratch_bytes = 100ull << 20;
        const LoadAdmission a = admit_model_load(s, p, f, 0);
        ModelFootprint small; small.file_bytes = 300ull << 20; small.kv_bytes = 64ull << 20; small.scratch_bytes = 96ull << 20;
        const LoadAdmission b = admit_model_load(s, p, small, 0);
        return !a.admit && a.diagnostic == DiagnosticCode::ModelDoesNotFit && b.admit && b.threads == 2 && b.warning &&
               b.reason.find("memory-mapped") != std::string::npos; }},
    {"a06_unknown_memory_admits_with_warning_or_refuses_by_policy", [] {
        ResourcePolicy p; CapSample s;
        ModelFootprint f; f.kv_bytes = 1ull << 20;
        const LoadAdmission a = admit_model_load(s, p, f, 0);
        ResourcePolicy strict; strict.require_known_memory = true;
        const LoadAdmission b = admit_model_load(s, strict, f, 0);
        return a.admit && a.warning && !a.memory_known && !b.admit && b.diagnostic == DiagnosticCode::ResourceUnknown; }},
    {"a07_gpu_layers_never_raised", [] {
        ResourcePolicy p; p.approved_gpu_layers = 20;
        CapSample s; s.sampled_at_ms = 0; s.ram_available = 16ull << 30; s.ram_total = 32ull << 30;
        s.vram_total = 8ull << 30; s.vram_free = 8ull << 30;          // a whole free RTX-class GPU
        const LoadAdmission a = admit_model_load(s, p, ModelFootprint{}, 0);
        ResourcePolicy none;                                          // CPU-only approval stays CPU-only
        const LoadAdmission b = admit_model_load(s, none, ModelFootprint{}, 0);
        return a.admit && a.gpu_layers == 20 && b.admit && b.gpu_layers == 0; }},
    {"a07_gpu_headroom_strict_vs_fallback", [] {
        ResourcePolicy strict; strict.approved_gpu_layers = 33;
        CapSample s; s.sampled_at_ms = 0; s.vram_total = 8ull << 30; s.vram_free = 1ull << 30;   // below 25% reserve
        const LoadAdmission a = admit_model_load(s, strict, ModelFootprint{}, 0);
        ResourcePolicy fb = strict; fb.allow_cpu_fallback = true;
        const LoadAdmission b = admit_model_load(s, fb, ModelFootprint{}, 0);
        return !a.admit && a.diagnostic == DiagnosticCode::ModelDoesNotFit && b.admit && b.gpu_layers == 0 && b.warning; }},
    {"a11_single_lease_busy", [] {
        LeaseRegistry reg;
        LeaseGuard first(reg);
        LeaseGuard second(reg);
        const bool busy = first.acquired() && !second.acquired();
        return busy && reg.held(); }},
    {"a05_worker_typed_partial_reported", [] {
        auto e = std::make_unique<TypedFake>();
        InferenceWorker w(std::move(e), 2, 1024);
        auto t = w.submit("hello");
        const auto r = t.result.get();
        return r.code == InferenceWorker::ResultCode::Completed && r.text == "capped answer" && r.has_typed &&
               r.typed.outcome == TurnOutcome::Partial && r.typed.stop == StopReason::TotalTokens; }},
    {"a05_worker_cancel_active_observed", [] {
        auto e = std::make_unique<TypedFake>(); e->mode = TypedFake::Mode::WaitCancel;
        InferenceWorker w(std::move(e), 2, 1024);
        auto t = w.submit("long job");
        bool wrong = w.cancel_active(t.id + 99);
        bool hit = false;
        for (int i = 0; i < 300 && !hit; ++i) { hit = w.cancel_active(t.id); if (!hit) std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
        const auto r = t.result.get();
        return !wrong && hit && r.code == InferenceWorker::ResultCode::Cancelled && r.has_typed && r.typed.body == "pre"; }},
    {"a07_worker_submit_options_reach_engine", [] {
        auto e = std::make_unique<TypedFake>();
        TypedFake* fake = e.get();
        InferenceWorker w(std::move(e), 2, 1024);
        InferenceWorker::SubmitOptions o;
        o.adaptive = true; o.intent = TaskIntent::Research; o.client_max_body_bytes = 16000; o.client_deadline_ms = 99;
        w.submit("grounded prompt with source text that mentions code and SDL", o).result.get();
        const TypedTurnOptions first = fake->seen;
        InferenceWorker::SubmitOptions classify; classify.adaptive = true;      // no trusted intent: classify own text
        w.submit("Write a C++ function", classify).result.get();
        const TypedTurnOptions second = fake->seen;
        w.submit("Write a C++ function").result.get();                           // legacy submit
        const TypedTurnOptions third = fake->seen;
        return first.adaptive && first.intent == TaskIntent::Research && first.client_max_body_bytes == 16000 &&
               first.client_deadline_ms == 99 && first.cancel != nullptr &&
               second.adaptive && second.intent == TaskIntent::Code && !third.adaptive && third.intent == TaskIntent::QuickChat; }},
    {"a08_v1_reply_with_verified_footer_bounded", [] {
        const std::string footer = "\n\n[Verified read-only source, NOT model-generated]\n" + std::string(600, 'e');
        GenerationResult done; done.outcome = TurnOutcome::Completed; done.stop = StopReason::ModelEog; done.body = "short answer";
        const auto a = v2::compose_v1_reply(done, footer, 16384);
        GenerationResult big = done; big.body = std::string(20000, 'b');
        const auto b = v2::compose_v1_reply(big, footer, 16384);
        GenerationResult part; part.outcome = TurnOutcome::Partial; part.stop = StopReason::TotalTokens; part.body = "cut";
        const auto c = v2::compose_v1_reply(part, footer, 16384);
        GenerationResult fail; fail.outcome = TurnOutcome::Failed; fail.stop = StopReason::DecodeError;
        const auto d = v2::compose_v1_reply(fail, footer, 16384);
        const auto e = v2::compose_v1_reply(done, footer, 700);                       // footer cannot fit: dropped whole
        return a.payload == done.body + footer && !a.marked &&
               b.marked && b.payload.size() <= 16384 && b.payload.size() > 16000 && b.payload.compare(b.payload.size() - footer.size(), footer.size(), footer) == 0 &&
               c.marked && c.payload.find("stop=total-tokens") != std::string::npos && c.payload.size() == c.payload.find(footer) + footer.size() &&
               d.is_error && d.payload.find(footer) == std::string::npos && e.payload == done.body; }},
    {"a12_status_tokens_and_operator_notes", [] {
        GenerationResult c; c.outcome = TurnOutcome::Completed; c.stop = StopReason::ModelEog; c.body = "x";
        GenerationResult p; p.outcome = TurnOutcome::Partial; p.stop = StopReason::TotalTokens; p.body = "y"; p.counters.accepted = 128;
        GenerationResult k; k.outcome = TurnOutcome::Cancelled; k.stop = StopReason::Cancelled;
        GenerationResult f; f.outcome = TurnOutcome::Failed; f.stop = StopReason::ModelEog;
        GenerationResult e; e.outcome = TurnOutcome::Partial; e.stop = StopReason::ModelEog; e.check = StructureCheck::Incomplete; e.body = "```";
        return result_status_token(c) == "completed" && result_status_token(p) == "partial stop=total-tokens" &&
               result_status_token(k) == "cancelled" && result_status_token(f) == "failed stop=model-eog" &&
               operator_outcome_note(c).empty() && operator_outcome_note(p).find("token budget (128 tokens)") != std::string::npos &&
               operator_outcome_note(f) == "the model produced no text" &&
               operator_outcome_note(e).find("structurally incomplete") != std::string::npos; }},
    // ---- A08 transport byte boundaries --------------------------------------------------------
    {"a08_v1_codec_boundaries_unchanged", [] {
        nanshe::transport::FrameBytes fb{};
        using nanshe::transport::FrameType;
        return nanshe::transport::encode_header(FrameType::Prompt, 1024, fb) && !nanshe::transport::encode_header(FrameType::Prompt, 1025, fb) &&
               nanshe::transport::encode_header(FrameType::Response, 16383, fb) && nanshe::transport::encode_header(FrameType::Response, 16384, fb) &&
               nanshe::transport::encode_header(FrameType::Response, 16385, fb) && nanshe::transport::encode_header(FrameType::Response, 65536, fb) &&
               !nanshe::transport::encode_header(FrameType::Response, 65537, fb); }},
    {"a08_v2_roundtrip_sizes", [] {
        for (std::size_t n : {std::size_t(1), std::size_t(16383), std::size_t(16384), std::size_t(16385), std::size_t(65536)}) {
            GenerationResult r; r.outcome = TurnOutcome::Completed; r.stop = StopReason::ModelEog; r.check = StructureCheck::NotApplicable;
            r.backend = BackendKind::Mock; r.body = std::string(n, 'b'); r.body[n / 2] = '\n';
            r.counters.sampled = 5; r.counters.accepted = 4; r.counters.emitted = 4; r.counters.body_bytes = n; r.counters.slices = 1;
            std::vector<v2::Frame> frames; std::string why;
            const v2::Caps caps{65536, 1024, 0};
            if (!v2::produce_response(r, 77, caps, frames, why)) { std::cerr << why << "\n"; return false; }
            v2::ResponseAssembler a(caps);
            for (const auto& f : frames) if (a.feed(f.data(), f.size()) != v2::Status::Ok) return false;
            if (!a.complete() || a.body() != r.body || a.final_frame().turn_id != 77 || frames.size() != (n + 16383) / 16384 + 1) return false;
        }
        return true; }},
    {"a08_v2_negotiated_low_cap_enforced", [] {
        GenerationResult r; r.outcome = TurnOutcome::Completed; r.stop = StopReason::ModelEog; r.check = StructureCheck::NotApplicable;
        r.backend = BackendKind::Cpu; r.body = std::string(5000, 'x'); r.counters = {}; r.counters.sampled = 1; r.counters.body_bytes = 5000;
        const v2::Caps caps = v2::negotiate({65536, 1024, v2::KnownFeatures}, {4096, 512, v2::FeatureCancel});
        std::vector<v2::Frame> frames; std::string why;
        return caps.max_body == 4096 && caps.max_prompt == 512 && caps.features == v2::FeatureCancel &&
               !v2::produce_response(r, 1, caps, frames, why) && frames.empty(); }},
    {"a08_v2_split_multibyte_staged", [] {
        GenerationResult r; r.outcome = TurnOutcome::Partial; r.stop = StopReason::TotalTokens; r.check = StructureCheck::NotRun;
        r.backend = BackendKind::Cpu;
        r.body = std::string(16383, 'a') + "\xE2\x9C\x93" + "tail";
        r.counters.sampled = 9; r.counters.accepted = 9; r.counters.emitted = 9; r.counters.body_bytes = r.body.size();
        std::vector<v2::Frame> frames; std::string why;
        if (!v2::produce_response(r, 5, {65536, 1024, 0}, frames, why)) return false;
        v2::ResponseAssembler a({65536, 1024, 0});
        for (const auto& f : frames) if (a.feed(f.data(), f.size()) != v2::Status::Ok) return false;
        return a.complete() && a.body() == r.body; }},
    {"a08_v2_rejects_tampering_and_missing_final", [] {
        GenerationResult r; r.outcome = TurnOutcome::Completed; r.stop = StopReason::ModelEog; r.check = StructureCheck::Passed;
        r.backend = BackendKind::Cpu; r.body = "hello"; r.counters.sampled = 2; r.counters.accepted = 1; r.counters.emitted = 1; r.counters.body_bytes = 5;
        std::vector<v2::Frame> frames; std::string why;
        if (!v2::produce_response(r, 9, {65536, 1024, 0}, frames, why) || frames.size() != 2) return false;
        // missing Final -> delivery incomplete, not model truncation
        v2::ResponseAssembler a({65536, 1024, 0});
        a.feed(frames[0].data(), frames[0].size());
        const bool truncated = !a.complete() && a.finish() == v2::Status::Truncated;
        // tampered body byte -> digest mismatch
        auto tampered = frames; tampered[0][v2::HeaderBytes] = 'j';
        v2::ResponseAssembler b({65536, 1024, 0});
        b.feed(tampered[0].data(), tampered[0].size());
        const bool digest = b.feed(tampered[1].data(), tampered[1].size()) == v2::Status::DigestMismatch;
        // wrong sequence
        v2::ResponseAssembler c({65536, 1024, 0});
        const bool seq = c.feed(frames[1].data(), frames[1].size()) == v2::Status::BadSequence;
        // frame after Final
        v2::ResponseAssembler d({65536, 1024, 0});
        d.feed(frames[0].data(), frames[0].size()); d.feed(frames[1].data(), frames[1].size());
        const bool after = d.feed(frames[0].data(), frames[0].size()) == v2::Status::BadState;
        return truncated && digest && seq && after; }},
    {"a08_v2_final_combinations", [] {
        v2::Final f; f.outcome = 1; f.stop = 1; f.check = 1; f.backend = 1; f.body_bytes = 3; f.sampled = 2; f.accepted = 1; f.emitted = 1; f.turn_id = 1;
        const bool ok = v2::validate_final(f) == v2::Status::Ok;
        v2::Final step = f; step.stop = 3;                     // StepBudget illegal in Final
        v2::Final refused = f; refused.outcome = 3; refused.stop = 13;   // refused with decode counters
        v2::Final comp_trunc = f; comp_trunc.stop = 4;          // Completed after TotalTokens
        v2::Final failed_body = f; failed_body.outcome = 4;      // Failed with body
        v2::Final order = f; order.emitted = 3;                  // emitted > accepted
        return ok && v2::validate_final(step) == v2::Status::BadFinal && v2::validate_final(refused) == v2::Status::BadFinal &&
               v2::validate_final(comp_trunc) == v2::Status::BadFinal && v2::validate_final(failed_body) == v2::Status::BadFinal &&
               v2::validate_final(order) == v2::Status::BadFinal; }},
    {"a08_legacy_v1_delivery_bounded_and_marked", [] {
        GenerationResult done; done.outcome = TurnOutcome::Completed; done.stop = StopReason::ModelEog; done.body = std::string(16384, 'c');
        const auto a = v2::legacy_v1_delivery(done, 16384);
        GenerationResult big = done; big.body = std::string(16385, 'c');
        const auto b = v2::legacy_v1_delivery(big, 16384);
        GenerationResult part; part.outcome = TurnOutcome::Partial; part.stop = StopReason::TotalTokens; part.body = "int main() { printf(\"SDL";
        const auto c = v2::legacy_v1_delivery(part, 16384);
        GenerationResult fail; fail.outcome = TurnOutcome::Failed; fail.stop = StopReason::ModelEog; fail.diagnostic = DiagnosticCode::EmptyOutput;
        const auto d = v2::legacy_v1_delivery(fail, 16384);
        GenerationResult huge = done; huge.body = std::string(65536, 'h');
        const auto e = v2::legacy_v1_delivery(huge, 65536);
        return !a.is_error && a.payload == done.body && !a.marked &&
               b.marked && b.payload.size() <= 16384 && b.payload.find("of 16385 bytes shown]") != std::string::npos &&
               c.marked && c.payload.rfind(part.body, 0) == 0 && c.payload.find("response incomplete: partial, stop=total-tokens") != std::string::npos &&
               d.is_error && d.payload.find("diagnostic=empty-output") != std::string::npos &&
               !e.is_error && e.payload.size() == 65536; }},
    // ---- A12 SDL2 layer-by-layer diagnosis (deterministic fixture) -----------------------------
    {"a12_sdl2_fixture_layer_trace", [] {
        const std::vector<std::string> pieces = chunk(kSdl, 4);
        // (1) legacy budget: what the historical 128-token path would produce
        FakeClock c1; ScriptBackend b1; b1.pieces = pieces;
        GenerationTurn t1(b1, c1, 40, 2048, legacy_plan(40, 2048, 65536).limits());
        auto legacy = run_generation_turn(t1, legacy_plan(40, 2048, 65536).continuation(), TaskIntent::Code, BackendKind::Mock);
        // (2) adaptive Code plan with same-turn continuation
        PlanInput in; in.intent = TaskIntent::Code; in.input_tokens = 40; in.runtime_context = 2048;
        const TurnPlan plan = plan_turn(in, PlannerPolicy{});
        FakeClock c2; ScriptBackend b2; b2.pieces = pieces;
        GenerationTurn t2(b2, c2, 40, 2048, plan.limits());
        auto adaptive = run_generation_turn(t2, plan.continuation(), TaskIntent::Code, BackendKind::Mock);
        // worker/history layer: full body delivered, bounded projection replayed
        bool ex = false;
        const std::string projection = replay_projection(adaptive.body, false, 1024, ex);
        // transport layers: v1 legacy client (16 KiB store) and staged v2
        const auto v1 = v2::legacy_v1_delivery(legacy, 16384);
        std::vector<v2::Frame> frames; std::string why;
        v2::produce_response(adaptive, 2, {65536, 1024, 0}, frames, why);
        v2::ResponseAssembler asmb({65536, 1024, 0});
        for (const auto& f : frames) asmb.feed(f.data(), f.size());
        const auto digest = salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(kSdl.data()), kSdl.size());
        std::cout << "TRACE fixture_bytes=" << kSdl.size() << " fixture_tokens=" << pieces.size()
                  << " | legacy: " << describe_result(legacy) << " | legacy_v1_payload_bytes=" << v1.payload.size()
                  << " marked=" << v1.marked << " | adaptive: " << describe_result(adaptive)
                  << " | replay_bytes=" << projection.size() << " excerpted=" << ex
                  << " | v2_frames=" << frames.size() << " v2_complete=" << asmb.complete() << " v2_body_bytes=" << asmb.body().size() << "\n";
        return inv(legacy) && legacy.outcome == TurnOutcome::Partial && legacy.stop == StopReason::TotalTokens &&
               legacy.check == StructureCheck::Incomplete && legacy.body.size() < kSdl.size() && kSdl.rfind(legacy.body, 0) == 0 &&
               v1.marked && v1.payload.find("stop=total-tokens") != std::string::npos &&
               inv(adaptive) && adaptive.outcome == TurnOutcome::Completed && adaptive.body == kSdl && adaptive.check == StructureCheck::Passed &&
               ex == (kSdl.size() > 1024) && projection.size() <= 1024 &&
               asmb.complete() && asmb.body() == kSdl && std::equal(digest.begin(), digest.end(), asmb.final_frame().digest.begin()); }},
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

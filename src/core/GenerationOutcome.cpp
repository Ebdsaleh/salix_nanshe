#include <core/GenerationOutcome.h>
#include <cctype>
#include <sstream>
#include <vector>

namespace nanshe::core {

const char* stop_reason_name(StopReason s) noexcept {
    switch (s) {
    case StopReason::None: return "none";
    case StopReason::ModelEog: return "model-eog";
    case StopReason::ConfiguredStop: return "configured-stop";
    case StopReason::StepBudget: return "step-budget";
    case StopReason::TotalTokens: return "total-tokens";
    case StopReason::Context: return "context";
    case StopReason::OutputBytes: return "output-bytes";
    case StopReason::Deadline: return "deadline";
    case StopReason::Cancelled: return "cancelled";
    case StopReason::ResourcePressure: return "resource-pressure";
    case StopReason::DecodeError: return "decode-error";
    case StopReason::InvalidOutput: return "invalid-output";
    case StopReason::UnknownLegacy: return "unknown-legacy";
    case StopReason::AdmissionRefused: return "admission-refused";
    }
    return "unknown";
}
const char* outcome_name(TurnOutcome o) noexcept {
    switch (o) {
    case TurnOutcome::Completed: return "completed";
    case TurnOutcome::Partial: return "partial";
    case TurnOutcome::Refused: return "refused";
    case TurnOutcome::Failed: return "failed";
    case TurnOutcome::Cancelled: return "cancelled";
    }
    return "unknown";
}
const char* structure_check_name(StructureCheck c) noexcept {
    switch (c) {
    case StructureCheck::NotApplicable: return "not-applicable";
    case StructureCheck::NotRun: return "not-run";
    case StructureCheck::Passed: return "lexical-passed";
    case StructureCheck::Incomplete: return "incomplete";
    case StructureCheck::Invalid: return "invalid";
    }
    return "unknown";
}
const char* backend_kind_name(BackendKind b) noexcept {
    switch (b) {
    case BackendKind::Cpu: return "cpu";
    case BackendKind::VerifiedCuda: return "verified-cuda-offload";
    case BackendKind::Unverified: return "unverified";
    case BackendKind::Mock: return "mock";
    }
    return "unknown";
}
const char* diagnostic_name(DiagnosticCode d) noexcept {
    switch (d) {
    case DiagnosticCode::None: return "none";
    case DiagnosticCode::EmptyOutput: return "empty-output";
    case DiagnosticCode::BadInput: return "bad-input";
    case DiagnosticCode::Busy: return "busy";
    case DiagnosticCode::UnsupportedProfile: return "unsupported-profile";
    case DiagnosticCode::ResourceUnknown: return "resource-unknown";
    case DiagnosticCode::ModelDoesNotFit: return "model-does-not-fit";
    case DiagnosticCode::UnsafeLiteral: return "unsafe-literal";
    case DiagnosticCode::StorageUnavailable: return "storage-unavailable";
    }
    return "unknown";
}
const char* intent_name(TaskIntent i) noexcept {
    switch (i) {
    case TaskIntent::QuickChat: return "quick-chat";
    case TaskIntent::Explain: return "explain";
    case TaskIntent::Code: return "code";
    case TaskIntent::Analysis: return "analysis";
    case TaskIntent::Research: return "research";
    }
    return "unknown";
}

namespace {
bool cont(unsigned char b) noexcept { return b >= 0x80 && b <= 0xbf; }
// Length of the valid code point at s[i] (1-4), 0 when invalid, or -1 when the bytes
// available are a valid but incomplete prefix of a code point.
int code_point(std::string_view s, std::size_t i) noexcept {
    const auto a = static_cast<unsigned char>(s[i]);
    if (a < 0x80) return 1;
    int need = 0;
    if (a >= 0xc2 && a <= 0xdf) need = 2;
    else if (a >= 0xe0 && a <= 0xef) need = 3;
    else if (a >= 0xf0 && a <= 0xf4) need = 4;
    else return 0;
    for (int k = 1; k < need; ++k) {
        if (i + static_cast<std::size_t>(k) >= s.size()) return -1;
        const auto b = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
        if (!cont(b)) return 0;
        if (k == 1) {
            if (a == 0xe0 && b < 0xa0) return 0;
            if (a == 0xed && b > 0x9f) return 0;
            if (a == 0xf0 && b < 0x90) return 0;
            if (a == 0xf4 && b > 0x8f) return 0;
        }
    }
    return need;
}
} // namespace

bool valid_utf8(std::string_view text) noexcept {
    bool invalid = false;
    return complete_utf8_prefix(text, invalid) == text.size() && !invalid;
}
std::size_t complete_utf8_prefix(std::string_view text, bool& invalid) noexcept {
    invalid = false;
    std::size_t i = 0;
    while (i < text.size()) {
        const int n = code_point(text, i);
        if (n == 0) { invalid = true; return i; }
        if (n < 0) return i;
        i += static_cast<std::size_t>(n);
    }
    return i;
}
std::size_t utf8_floor(std::string_view text, std::size_t max_bytes) noexcept {
    if (text.size() <= max_bytes) return text.size();
    std::size_t n = max_bytes;
    while (n > 0 && cont(static_cast<unsigned char>(text[n]))) --n;
    return n;
}

namespace {
std::string lower_tag(std::string_view s) {
    std::string out;
    for (const char c : s) {
        if (c == ' ' || c == '\t' || c == '{') break;
        out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    }
    return out;
}
enum class Lex { CLike, CLikeNoChar, Template, None };
// The one lexer allowlist, shared by assess_structure and fence_coverage. Takes the raw tag
// (as lower_tag would cut it) and lower-cases ASCII itself, without allocating; the longest
// allowlisted tag is 10 bytes, so a longer tag can never match.
Lex lexer_for_view(std::string_view raw) noexcept {
    char buf[16];
    if (raw.size() >= sizeof buf) return Lex::None;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        buf[i] = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    const std::string_view tag(buf, raw.size());
    static const char* clike[] = {"c", "cpp", "c++", "cc", "cxx", "h", "hpp", "hxx", "java", "cs", "csharp", "c#",
                                  "swift", "kotlin", "kt", "go", "scala", "php", "dart", "json", "glsl", "hlsl", "objc"};
    for (const char* t : clike) if (tag == t) return Lex::CLike;
    if (tag == "rust" || tag == "rs") return Lex::CLikeNoChar;
    if (tag == "js" || tag == "javascript" || tag == "ts" || tag == "typescript" || tag == "jsx" || tag == "tsx") return Lex::Template;
    return Lex::None;
}
Lex lexer_for(const std::string& tag) { return lexer_for_view(tag); }
// The fence-line rule: up to three leading spaces, then ``` or ~~~ (so ```` also opens/closes).
// `k` is set to the offset of the fence characters.
bool fence_line(std::string_view line, std::size_t& k) noexcept {
    k = 0;
    while (k < line.size() && k < 3 && line[k] == ' ') ++k;
    return line.compare(k, 3, "```") == 0 || line.compare(k, 3, "~~~") == 0;
}
// The raw tag after a fence, cut where lower_tag cuts it.
std::string_view fence_tag(std::string_view after_fence) noexcept {
    std::size_t n = 0;
    while (n < after_fence.size() && after_fence[n] != ' ' && after_fence[n] != '\t' && after_fence[n] != '{') ++n;
    return after_fence.substr(0, n);
}
// Bracket/string/comment balance for C-family code. Incomplete: something left open at the
// end (the classic cut-off). Invalid: a closing bracket that does not match.
StructureCheck lex_check(std::string_view code, Lex mode) {
    std::vector<char> stack;
    enum { Normal, LineComment, BlockComment, Str, Chr, Tpl, Raw } st = Normal;
    std::string raw_end;
    for (std::size_t i = 0; i < code.size(); ++i) {
        const char c = code[i];
        const char n = i + 1 < code.size() ? code[i + 1] : '\0';
        switch (st) {
        case Normal:
            if (c == '/' && n == '/') { st = LineComment; ++i; }
            else if (c == '/' && n == '*') { st = BlockComment; ++i; }
            else if (c == 'R' && n == '"' && mode == Lex::CLike && (i == 0 || !(std::isalnum(static_cast<unsigned char>(code[i - 1])) || code[i - 1] == '_'))) {
                const std::size_t open = code.find('(', i + 2);
                if (open == std::string_view::npos || open - (i + 2) > 16) return StructureCheck::Incomplete;
                raw_end = ")" + std::string(code.substr(i + 2, open - (i + 2))) + "\"";
                st = Raw; i = open;
            }
            else if (c == '"') st = Str;
            else if (c == '\'' && mode != Lex::CLikeNoChar &&
                     !(i > 0 && std::isxdigit(static_cast<unsigned char>(code[i - 1])) &&
                       std::isxdigit(static_cast<unsigned char>(n)) &&
                       // C++14 digit separator (1'000'000, 0xFF'FF) vs a char literal ('a')
                       (i < 2 || !(code[i - 2] == '\'' || code[i - 2] == '\\'))))
                st = Chr;
            else if (c == '`' && mode == Lex::Template) st = Tpl;
            else if (c == '(' || c == '[' || c == '{') stack.push_back(c);
            else if (c == ')' || c == ']' || c == '}') {
                const char want = c == ')' ? '(' : (c == ']' ? '[' : '{');
                if (stack.empty() || stack.back() != want) return StructureCheck::Invalid;
                stack.pop_back();
            }
            break;
        case LineComment: if (c == '\n') st = Normal; break;
        case BlockComment: if (c == '*' && n == '/') { st = Normal; ++i; } break;
        case Str: if (c == '\\') ++i; else if (c == '"') st = Normal; else if (c == '\n' && mode != Lex::Template) return StructureCheck::Incomplete; break;
        case Chr: if (c == '\\') ++i; else if (c == '\'') st = Normal; else if (c == '\n') return StructureCheck::Incomplete; break;
        case Tpl: if (c == '\\') ++i; else if (c == '`') st = Normal; break;
        case Raw:
            if (code.compare(i, raw_end.size(), raw_end) == 0) { i += raw_end.size() - 1; st = Normal; }
            break;
        }
    }
    if (st == Str || st == Chr || st == BlockComment || st == Tpl || st == Raw || !stack.empty()) return StructureCheck::Incomplete;
    return StructureCheck::Passed;
}
} // namespace

namespace {
// Unfenced C-family code shape. Conservative on purpose: prose replies to a code request
// (an explanation, a refusal) are not code.
struct CodeShape { std::size_t code_lines = 0, lines = 0; bool brace = false, include = false; };
CodeShape unfenced_code_shape(std::string_view body) {
    CodeShape sh;
    std::size_t pos = 0;
    while (pos < body.size()) {
        std::size_t eol = body.find('\n', pos);
        if (eol == std::string_view::npos) eol = body.size();
        std::string_view line = body.substr(pos, eol - pos);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) line.remove_suffix(1);
        if (!line.empty()) {
            ++sh.lines;
            const char last = line.back();
            if (last == ';' || last == '{' || last == '}') ++sh.code_lines;
            if (line.find('{') != std::string_view::npos || line.find('}') != std::string_view::npos) sh.brace = true;
            if (line.rfind("#include", 0) == 0) { sh.include = true; ++sh.code_lines; }
        }
        pos = eol + 1;
    }
    return sh;
}
} // namespace

StructureCheck assess_structure(std::string_view body, TaskIntent intent) noexcept {
    try {
        bool in_block = false;
        bool any_fence = false;
        std::string tag;
        std::string block;
        StructureCheck worst = StructureCheck::Passed;
        std::size_t pos = 0;
        while (pos <= body.size()) {
            const std::size_t eol = body.find('\n', pos);
            const std::string_view line = body.substr(pos, eol == std::string_view::npos ? std::string_view::npos : eol - pos);
            std::size_t k = 0;
            const bool fence = fence_line(line, k);
            if (fence) {
                any_fence = true;
                if (!in_block) { in_block = true; tag = lower_tag(line.substr(k + 3)); block.clear(); }
                else {
                    in_block = false;
                    const Lex mode = lexer_for(tag);
                    if (mode != Lex::None) {
                        const StructureCheck c = lex_check(block, mode);
                        if (c == StructureCheck::Invalid) worst = StructureCheck::Invalid;
                        else if (c == StructureCheck::Incomplete && worst != StructureCheck::Invalid) worst = StructureCheck::Incomplete;
                    }
                }
            } else if (in_block) {
                block.append(line);
                block.push_back('\n');
            }
            if (eol == std::string_view::npos) break;
            pos = eol + 1;
        }
        if (!any_fence) {
            if (intent != TaskIntent::Code) return StructureCheck::NotApplicable;
            // A code request answered with unfenced C-family code gets the same lexical
            // check; a prose answer (e.g. an explanation or a refusal) is not code.
            const CodeShape sh = unfenced_code_shape(body);
            if (sh.brace && sh.code_lines >= 3 && sh.code_lines * 3 >= sh.lines) return lex_check(body, Lex::CLike);
            // Some code-like lines but too little to judge: generated code, structure unverified.
            if (sh.brace || sh.include || sh.code_lines >= 2) return StructureCheck::NotRun;
            return StructureCheck::NotApplicable;
        }
        if (in_block) return worst == StructureCheck::Invalid ? StructureCheck::Invalid : StructureCheck::Incomplete;
        return worst;
    } catch (...) {
        return StructureCheck::NotRun;
    }
}

FenceCoverage fence_coverage(std::string_view body) noexcept {
    FenceCoverage fc;
    const auto bump = [](std::uint32_t& v) noexcept { if (v != UINT32_MAX) ++v; };
    bool in_block = false;
    bool lexed = false;
    bool unlabelled = false;
    std::size_t pos = 0;
    while (pos <= body.size()) {
        const std::size_t eol = body.find('\n', pos);
        const std::string_view line = body.substr(pos, eol == std::string_view::npos ? std::string_view::npos : eol - pos);
        std::size_t k = 0;
        if (fence_line(line, k)) {
            if (!in_block) {
                in_block = true;
                const std::string_view tag = fence_tag(line.substr(k + 3));
                lexed = lexer_for_view(tag) != Lex::None;
                unlabelled = tag.empty();
            } else {
                in_block = false;
                if (lexed) bump(fc.checked);
                else {
                    bump(fc.unchecked);
                    if (unlabelled) bump(fc.unlabelled);
                }
            }
        }
        if (eol == std::string_view::npos) break;
        pos = eol + 1;
    }
    if (in_block) bump(fc.unclosed);
    return fc;
}

TurnOutcome classify_outcome(StopReason stop, bool has_body, StructureCheck check) noexcept {
    if (stop == StopReason::Cancelled) return TurnOutcome::Cancelled;
    if (stop == StopReason::AdmissionRefused) return TurnOutcome::Refused;
    if (!has_body || stop == StopReason::InvalidOutput || stop == StopReason::UnknownLegacy || stop == StopReason::None ||
        stop == StopReason::StepBudget) return TurnOutcome::Failed;
    if ((stop == StopReason::ModelEog || stop == StopReason::ConfiguredStop) &&
        (check == StructureCheck::Passed || check == StructureCheck::NotApplicable)) return TurnOutcome::Completed;
    return TurnOutcome::Partial;
}

bool result_invariants_hold(const GenerationResult& r, std::string* why) {
    auto bad = [&](const char* w) { if (why) *why = w; return false; };
    const auto& c = r.counters;
    if (c.emitted > c.accepted || c.accepted > c.sampled) return bad("counter order emitted<=accepted<=sampled violated");
    if (c.body_bytes != r.body.size()) return bad("body_bytes does not match body");
    if (!valid_utf8(r.body)) return bad("body is not valid UTF-8");
    if (r.stop == StopReason::StepBudget || r.stop == StopReason::None) return bad("internal stop in final result");
    switch (r.outcome) {
    case TurnOutcome::Refused:
        if (r.stop != StopReason::AdmissionRefused) return bad("refused without admission-refused stop");
        if (c.sampled || c.accepted || c.emitted || !r.body.empty() || c.slices) return bad("refused with decode activity or body");
        return true;
    case TurnOutcome::Completed:
        if (r.stop != StopReason::ModelEog && r.stop != StopReason::ConfiguredStop) return bad("completed without a normal stop");
        if (r.check != StructureCheck::Passed && r.check != StructureCheck::NotApplicable) return bad("completed with failed/unrun structure check");
        if (r.body.empty()) return bad("completed with empty body");
        return true;
    case TurnOutcome::Partial:
        if (r.body.empty()) return bad("partial without useful body");
        if (r.stop == StopReason::AdmissionRefused || r.stop == StopReason::Cancelled || r.stop == StopReason::InvalidOutput) return bad("partial with incompatible stop");
        return true;
    case TurnOutcome::Failed:
        if (!r.body.empty()) return bad("failed result carries a body");
        if (r.stop == StopReason::AdmissionRefused) return bad("failed masquerading refusal");
        return true;
    case TurnOutcome::Cancelled:
        if (r.stop != StopReason::Cancelled) return bad("cancelled without cancelled stop");
        return true;
    }
    return bad("unknown outcome");
}

std::string replay_projection(std::string_view body, bool incomplete, std::size_t max_bytes, bool& excerpted) {
    excerpted = false;
    if (body.empty() || !valid_utf8(body)) return std::string();
    const std::string inc = incomplete ? "\n[reply incomplete]" : "";
    if (body.size() + inc.size() <= max_bytes) return std::string(body) + inc;
    // Marker length depends on the digits of the kept count; size it with the worst case.
    const std::string probe = "\n[reply excerpted for context: first " + std::to_string(max_bytes) + " of " +
                              std::to_string(body.size()) + " bytes]";
    if (max_bytes < probe.size() + inc.size() + 16) return std::string();
    // Reserve room to close a code fence the cut may leave open, so the next turn does not
    // replay the model's own reply as an unterminated code block.
    static constexpr std::string_view fence_close = "\n```";
    std::size_t keep = utf8_floor(body, max_bytes - probe.size() - inc.size() - fence_close.size());
    // Prefer cutting at a line boundary when one is reasonably close.
    const std::size_t nl = body.rfind('\n', keep == 0 ? 0 : keep - 1);
    if (nl != std::string_view::npos && nl > 0 && keep - nl < 160) keep = nl;
    std::string out(body.substr(0, keep));
    std::size_t fences = 0;
    for (std::size_t pos = 0; pos <= out.size();) {
        const std::size_t eol = out.find('\n', pos);
        const std::string_view line = std::string_view(out).substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
        std::size_t k = 0;
        while (k < line.size() && k < 3 && line[k] == ' ') ++k;
        if (line.compare(k, 3, "```") == 0 || line.compare(k, 3, "~~~") == 0) ++fences;
        if (eol == std::string::npos) break;
        pos = eol + 1;
    }
    if (fences % 2 == 1) out.append(fence_close);
    const std::string marker = "\n[reply excerpted for context: first " + std::to_string(keep) + " of " +
                               std::to_string(body.size()) + " bytes]";
    excerpted = true;
    return out + marker + inc;
}

std::string describe_result(const GenerationResult& r) {
    std::ostringstream o;
    const auto& c = r.counters;
    o << "outcome=" << outcome_name(r.outcome) << " stop=" << stop_reason_name(r.stop)
      << " check=" << structure_check_name(r.check) << " intent=" << intent_name(r.intent)
      << " backend=" << backend_kind_name(r.backend);
    if (r.diagnostic != DiagnosticCode::None) o << " diagnostic=" << diagnostic_name(r.diagnostic);
    o << " prompt_tokens=" << c.prompt_tokens << " sampled=" << c.sampled << " accepted=" << c.accepted
      << " emitted=" << c.emitted << " slices=" << c.slices << " body_bytes=" << c.body_bytes
      << " context=" << c.context_tokens;
    if (c.dropped_incomplete_bytes) o << " dropped_incomplete_utf8_bytes=" << c.dropped_incomplete_bytes;
    if (r.continuation_declined != StopReason::None) o << " continuation_declined=" << stop_reason_name(r.continuation_declined);
    o << " prefill_ms=" << r.timings.prefill_ms << " first_token_ms=" << r.timings.first_token_ms
      << " decode_ms=" << r.timings.decode_ms << " total_ms=" << r.timings.total_ms;
    if (r.context_pairs_omitted) o << " context_pairs_omitted=" << r.context_pairs_omitted;
    o << " history=" << (r.history_committed ? (r.history_excerpted ? "committed-excerpt" : "committed") : "not-committed");
    return o.str();
}

std::string context_note(const GenerationResult& r) {
    if (r.context_pairs_omitted == 0) return std::string();
    return std::to_string(r.context_pairs_omitted) + (r.context_pairs_omitted == 1 ? " older exchange was" : " older exchanges were") +
           " left out of this turn's context to make room for the answer (stored history is unchanged)";
}

std::string result_status_token(const GenerationResult& r) {
    switch (r.outcome) {
    case TurnOutcome::Completed: return "completed";
    case TurnOutcome::Partial: return std::string("partial stop=") + stop_reason_name(r.stop);
    case TurnOutcome::Cancelled: return "cancelled";
    case TurnOutcome::Refused: return "refused";
    case TurnOutcome::Failed: return std::string("failed stop=") + stop_reason_name(r.stop);
    }
    return "unknown";
}

std::string operator_outcome_note(const GenerationResult& r) {
    if (r.outcome == TurnOutcome::Completed) return std::string();
    switch (r.stop) {
    case StopReason::TotalTokens:
        return "stopped at this turn's token budget (" + std::to_string(r.counters.accepted) + " tokens" +
               (r.continuation_declined == StopReason::StepBudget ? ", continuation declined: no new progress" : "") + ")";
    case StopReason::Context: return "the model context window is full";
    case StopReason::OutputBytes: return "the answer reached the byte ceiling";
    case StopReason::Deadline: return "the turn deadline was reached";
    case StopReason::ResourcePressure: return "stopped early because available memory fell below the reserve";
    case StopReason::DecodeError: return "a backend decode error occurred after partial output";
    case StopReason::Cancelled: return "cancelled";
    case StopReason::InvalidOutput: return "the model produced invalid or unsafe output";
    case StopReason::AdmissionRefused: return "the request was not admitted";
    case StopReason::ModelEog:
    case StopReason::ConfiguredStop:
        if (r.body.empty()) return "the model produced no text";
        if (r.check == StructureCheck::Incomplete) return "the model ended but the code is structurally incomplete (open fence/bracket/string)";
        if (r.check == StructureCheck::Invalid) return "the model ended but the code has mismatched brackets";
        if (r.check == StructureCheck::NotRun) return "generated code without a fenced block: structure not verified";
        return "the model ended";
    default: return std::string("stop=") + stop_reason_name(r.stop);
    }
}

} // namespace nanshe::core

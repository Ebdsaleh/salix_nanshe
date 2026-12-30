#include <core/InferencePlanner.h>
#include <algorithm>
#include <sstream>
#include <vector>

namespace nanshe::core {

IntentGrant candidate_grant(TaskIntent intent) noexcept {
    switch (intent) {
    // NANSHE-RESPONSE-DELIVERY-2X-M01: exactly 2x the DOT candidate values (first slice, total
    // and deadline together, so each grant keeps the same tokens-per-second assumption).
    case TaskIntent::QuickChat: return {128, 256, 60000};
    case TaskIntent::Explain: return {256, 768, 180000};
    case TaskIntent::Code: return {512, 1536, 360000};
    case TaskIntent::Analysis: return {384, 1280, 360000};
    case TaskIntent::Research: return {384, 1024, 360000};
    }
    return {128, 256, 60000};
}

namespace {
TurnPlan refuse(const PlanInput& in, InferenceFailureCode f, DiagnosticCode d) {
    TurnPlan p;
    p.admitted = false;
    p.intent = in.intent;
    p.input_tokens = in.input_tokens;
    p.failure = f;
    p.diagnostic = d;
    return p;
}
std::uint64_t sat_add(std::uint64_t a, std::uint64_t b) noexcept { return a > UINT64_MAX - b ? UINT64_MAX : a + b; }
} // namespace

TurnPlan plan_turn(const PlanInput& in, const PlannerPolicy& policy) noexcept {
    if (in.runtime_context == 0 || policy.context_ceiling == 0 || in.input_tokens == 0)
        return refuse(in, InferenceFailureCode::InvalidInput, DiagnosticCode::BadInput);
    std::uint32_t ctx = std::min(in.runtime_context, policy.context_ceiling);
    if (in.supported_context != 0) ctx = std::min(ctx, in.supported_context);
    const std::uint64_t need = static_cast<std::uint64_t>(in.input_tokens) + policy.guard_tokens;
    if (need >= ctx) return refuse(in, InferenceFailureCode::ContextLimit, DiagnosticCode::None);
    const auto available = static_cast<std::uint32_t>(ctx - need);
    auto g = candidate_grant(in.intent);
    // Only NSH2 automatic QuickChat. Keep equal slices for the repeated-output
    // check, the same two continuation opportunities and original time grant.
    if (in.resident_automatic && in.intent == TaskIntent::QuickChat) {
        g.first_tokens = 384;
        g.total_tokens = 1024;
    }
    std::uint32_t total = std::min({g.total_tokens, available, policy.max_total_tokens});
    if (in.resource_token_ceiling != 0) total = std::min(total, in.resource_token_ceiling);
    if (total == 0) return refuse(in, InferenceFailureCode::ContextLimit, DiagnosticCode::None);
    TurnPlan p;
    p.admitted = true;
    p.intent = in.intent;
    p.input_tokens = in.input_tokens;
    p.context_tokens = ctx;
    p.guard_tokens = policy.guard_tokens;
    p.available_tokens = available;
    p.total_tokens = total;
    p.first_tokens = std::min(g.first_tokens, total);
    p.step_tokens = p.first_tokens;
    if (total > p.first_tokens && p.step_tokens > 0) {
        const std::uint32_t remaining = total - p.first_tokens;
        const std::uint32_t needed = (remaining + p.step_tokens - 1) / p.step_tokens;
        p.max_continuations = std::min(policy.max_continuations, needed);
        // The plan states what the turn can actually deliver: a total beyond first + all
        // continuation slices is unreachable (Analysis: 384 + 2 x 384 = 1152 of 1280).
        p.total_tokens = std::min<std::uint32_t>(p.total_tokens, p.first_tokens + p.step_tokens * p.max_continuations);
    }
    p.max_body_bytes = policy.max_body_bytes;
    if (in.client_max_body_bytes != 0) p.max_body_bytes = std::min(p.max_body_bytes, in.client_max_body_bytes);
    p.deadline_ms = sat_add(in.now_ms, std::min(g.deadline_ms, policy.hard_deadline_ms));
    if (in.client_deadline_ms != 0) p.deadline_ms = std::min(p.deadline_ms, in.client_deadline_ms);
    return p;
}

std::uint32_t output_reserve(TaskIntent intent, const PlannerPolicy& policy) noexcept {
    const IntentGrant g = candidate_grant(intent);
    const std::uint32_t total = std::min(g.total_tokens, policy.max_total_tokens);
    const std::uint32_t first = std::min(g.first_tokens, total);
    const std::uint64_t reach = first + static_cast<std::uint64_t>(first) * policy.max_continuations;
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(total, reach));
}

TurnPlan legacy_plan(std::uint32_t input_tokens, std::uint32_t runtime_context, std::uint64_t max_body_bytes) noexcept {
    TurnPlan p;
    p.intent = TaskIntent::QuickChat;
    p.legacy = true;
    p.input_tokens = input_tokens;
    p.context_tokens = runtime_context;
    if (runtime_context == 0 || static_cast<std::uint64_t>(input_tokens) + 128 >= runtime_context) {
        p.failure = InferenceFailureCode::ContextLimit;
        return p;
    }
    p.admitted = true;
    p.available_tokens = runtime_context - input_tokens;
    p.first_tokens = p.step_tokens = p.total_tokens = 128;
    p.max_body_bytes = max_body_bytes;
    p.deadline_ms = 0;   // legacy: no generation deadline
    return p;
}

namespace {
std::vector<std::string> words(std::string_view text) {
    std::vector<std::string> out;
    std::string cur;
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        const bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '#';
        if (keep) cur.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
        else if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        if (out.size() > 400) break;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}
bool any_of_words(const std::vector<std::string>& w, std::initializer_list<const char*> set) {
    for (const auto& x : w) for (const char* s : set) if (x == s) return true;
    return false;
}
bool contains_lower(std::string_view text, std::string_view needle) {
    if (needle.size() > text.size()) return false;
    for (std::size_t i = 0; i + needle.size() <= text.size(); ++i) {
        bool eq = true;
        for (std::size_t k = 0; k < needle.size(); ++k) {
            char c = text[i + k];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (c != needle[k]) { eq = false; break; }
        }
        if (eq) return true;
    }
    return false;
}
} // namespace

TaskIntent classify_intent(std::string_view text, std::optional<TaskIntent> hint) {
    if (hint) return *hint;
    if (text.find("```") != std::string_view::npos) return TaskIntent::Code;
    const auto w = words(text.substr(0, std::min<std::size_t>(text.size(), 4096)));
    if (any_of_words(w, {"code", "program", "programs", "function", "functions", "script", "scripts", "implement",
                         "implementation", "compile", "compiler", "snippet", "source", "c++", "cpp", "python", "java",
                         "javascript", "typescript", "rust", "golang", "sdl", "sdl2", "opengl", "regex", "sql", "bash",
                         "powershell", "algorithm", "struct", "class", "debug", "refactor", "cmake", "makefile", "api"}))
        return TaskIntent::Code;
    if (any_of_words(w, {"analyze", "analyse", "analysis", "compare", "comparison", "evaluate", "assess", "tradeoff",
                         "tradeoffs", "review", "critique"}) || contains_lower(text, "pros and cons") || contains_lower(text, "trade-off"))
        return TaskIntent::Analysis;
    if (any_of_words(w, {"explain", "why", "describe", "teach", "elaborate", "difference"}) ||
        contains_lower(text, "how does") || contains_lower(text, "how do ") || contains_lower(text, "walk me through") ||
        text.size() > 240)
        return TaskIntent::Explain;
    return TaskIntent::QuickChat;
}

std::string describe_plan(const TurnPlan& p) {
    std::ostringstream o;
    o << "plan intent=" << intent_name(p.intent);
    if (p.legacy) o << " budget=legacy";
    o << " admitted=" << (p.admitted ? "yes" : "no");
    if (!p.admitted) { o << " failure=" << static_cast<int>(p.failure); return o.str(); }
    o << " input_tokens=" << p.input_tokens << " context=" << p.context_tokens << " guard=" << p.guard_tokens
      << " available=" << p.available_tokens << " first=" << p.first_tokens << " step=" << p.step_tokens
      << " total=" << p.total_tokens << " max_continuations=" << p.max_continuations
      << " max_body_bytes=" << p.max_body_bytes;
    return o.str();
}

} // namespace nanshe::core

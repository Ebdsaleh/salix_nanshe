// Comparison phrasings, implicit and explicit aspects, budgets and time limits (M07), through
// the registry. SYNTHETIC pages: this shows the accounting, not the truth of anything.
// Run with --demo to print the payloads.
#include <extensions/online_research/Registration.h>
#include <research/Json.h>
#include "OnlineResearchFixtureRunner.h"
#include <filesystem>
#include <set>
#include <thread>

namespace ext = nanshe::online_research_extension;
namespace reg = nanshe::extensions;
using nanshe::research::JsonValue;

static bool demo = false, ok = true;
static void check(bool value, const char* what) {
    if (!value) { std::cout << "FAIL " << what << "\n"; ok = false; }
}
static std::string state;
static reg::ExtensionResponse call(const std::string& op, std::map<std::string, std::string> args, const char* title = nullptr) {
    reg::ExtensionRequest q;
    q.id = ext::kId;
    q.op = op;
    q.state_dir = state;
    q.args = std::move(args);
    const auto r = reg::invoke_extension(q);
    if (demo && title) {
        std::cout << "\n=== " << title << "\n> " << op;
        for (const auto& [k, v] : q.args) std::cout << " " << k << "=" << v;
        std::cout << "\nstatus=" << r.status << " detail=" << r.detail << " payload_bytes=" << r.payload.size() << "\n" << r.payload << "\n";
    }
    return r;
}
static std::string ref_of(const reg::ExtensionResponse& r) {
    const auto at = r.detail.find("detail_ref=");
    return at == std::string::npos ? std::string() : r.detail.substr(at + 11);
}
static JsonValue parse(const std::string& text) {
    JsonValue v;
    std::string why;
    check(nanshe::research::parse_json(text, v, why), "payload is JSON");
    return v;
}
static std::string str(const JsonValue& v, const char* key) { const auto* p = v.str(key); return p ? *p : std::string(); }
static std::string raw_state(const std::string& payload) { return str(parse(payload), "state"); }

struct Read {
    std::vector<JsonValue> records;
    std::size_t pages = 0;
};
static Read read_all(const std::string& ref, const std::string& view, std::size_t max_bytes) {
    Read out;
    std::string page;
    bool complete = false;
    for (; out.pages < 64 && !complete; ++out.pages) {
        std::map<std::string, std::string> args{{"ref", ref}, {"view", view}, {"max_bytes", std::to_string(max_bytes)}};
        if (!page.empty()) args["page"] = page;
        const auto r = call("detail", args);
        check(r.ok && r.payload.size() <= max_bytes, "page within max_bytes");
        const auto v = parse(r.payload);
        const auto* records = v.get("records");
        if (!records) break;
        for (const auto& record : records->items) out.records.push_back(record);
        const auto* done = v.get("complete");
        complete = done && done->type == JsonValue::Type::Bool && done->boolean;
        page = str(v, "next_page");
        if (!complete && page.empty()) break;
    }
    check(complete, "every page delivered");
    return out;
}
static std::size_t count(const Read& r, const std::string& type) {
    std::size_t n = 0;
    for (const auto& x : r.records) n += str(x, "type") == type;
    return n;
}
static std::string coverage_line(const Read& r) {
    std::string out;
    for (const auto& x : r.records)
        if (str(x, "type") == "coverage") out += str(x, "need") + "=" + str(x, "after") + "(" + str(x, "origin") + "); ";
    return out;
}
static double num(const Read& r, const char* key) {
    for (const auto& x : r.records)
        if (str(x, "type") == "coverage_summary") {
            const auto* v = x.get(key);
            return v ? v->number : -1;
        }
    return -1;
}
static std::string plan_line(const std::string& q) {
    const auto p = nanshe::research::plan_investigation(q);
    std::string out = p.form + ":";
    for (const auto& s : p.subjects) out += " " + s;
    out += " |";
    for (const auto& n : p.needs) if (n.about.empty()) out += " " + n.label + ",";
    return out;
}
// Every claim names a retrievable source, every disagreement side a delivered claim, and
// every [n] in the short text a delivered source.
static void check_citations(const std::string& ref, const std::string& short_text) {
    const auto plain = read_all(ref, "records", 8192);
    std::set<std::string> sources, claims, numbers;
    for (const auto& r : plain.records) {
        if (str(r, "type") == "source") {
            sources.insert(str(r, "id"));
            const auto* n = r.get("n");
            if (n) numbers.insert(std::to_string(static_cast<int>(n->number)));
        }
        if (str(r, "type") == "claim") claims.insert(str(r, "id"));
    }
    for (const auto& r : plain.records) {
        if (str(r, "type") == "claim") check(sources.count(str(r, "source")) == 1, "claim has its source");
        if (str(r, "type") == "conflict") {
            const auto* sides = r.get("sides");
            if (sides) for (const auto& side : sides->items) check(claims.count(str(side, "claim")) == 1, "disputed side has its claim");
        }
    }
    for (std::size_t i = 0; i < short_text.size(); ++i) {
        if (short_text[i] != '[') continue;
        const auto end = short_text.find(']', i);
        if (end != std::string::npos && end - i <= 4)
            check(numbers.count(short_text.substr(i + 1, end - i - 1)) == 1, "short result cites a delivered source");
    }
}

int main(int argc, char** argv) {
    demo = argc > 1 && std::string(argv[1]) == "--demo";
    const auto dir = std::filesystem::temp_directory_path() / ("nanshe-phrasings-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    state = dir.string();
    check(ext::register_online_research(nanshe::research_test::fixture_run), "registers");
    const ext::ScopedCaller host("test-host");
    reg::set_extension_enabled(state, ext::kId, true);

    // Six ways of asking the same thing give the same parts and the same coverage.
    const std::string list = "rendering, input handling, API compatibility and migration requirements";
    const std::vector<std::string> phrasings{
        "Compare SDL2 and SDL3 in " + list + ".",
        "SDL2 vs SDL3: " + list,
        "How do SDL2 and SDL3 differ in " + list + "?",
        "What are the differences in " + list + " between SDL2 and SDL3?",
        "What are the pros and cons of SDL2 versus SDL3 for " + list + "?",
        "SDL2 compared to SDL3 on " + list};
    std::string expected;
    for (const auto& q : phrasings) {
        const auto r = call("ask", {{"question", q}, {"online", "1"}});
        const auto ref = ref_of(r);
        check(r.ok && r.payload.size() <= 768, "short result");
        const auto line = coverage_line(read_all(ref, "coverage", 8192));
        if (expected.empty()) expected = line;
        check(line == expected, "same coverage for every phrasing");
        check_citations(ref, r.payload);
        if (demo) std::cout << "\n> " << q << "\n  " << plan_line(q) << "\n  " << line << "\n";
    }
    check(expected.find("input handling=supported-by-source(asked)") != std::string::npos &&
          expected.find("API compatibility=conflicting(asked)") != std::string::npos &&
          expected.find("migration requirements=missing(asked)") != std::string::npos, "supported, disputed and missing parts");

    // Implicit aspects: pros and cons without a list.
    const auto pros = call("ask", {{"question", "Pros and cons of SDL2 and SDL3"}, {"online", "1"}}, "implicit aspects");
    const auto pros_parts = coverage_line(read_all(ref_of(pros), "coverage", 8192));
    check(pros_parts.find("advantages=supported-by-source(implicit)") != std::string::npos &&
          pros_parts.find("drawbacks=missing(implicit)") != std::string::npos, "implicit aspects covered separately");
    if (demo) std::cout << pros_parts << "\n";

    // Budgets: long quotations from many sources, one of which cannot be read.
    const auto big = call("ask", {{"question", "Compare SDL2 and SDL3 in rendering, audio, performance, licensing and platform support. "
                                               "Be verbose."}, {"online", "1"}}, "byte, source and consumer budgets reached");
    const auto ref = ref_of(big);
    const auto coverage = read_all(ref, "coverage", 8192);
    check(big.ok && big.payload.size() <= 768, "short result under load");
    check(big.payload.find("[7]") == std::string::npos, "a page's footnote mark is not a citation");
    check(num(coverage, "claims_omitted") > 0, "quotations omitted and counted");
    check(num(coverage, "evidence_bytes") <= nanshe::research::kMaxEvidenceBytes, "evidence byte budget");
    check(num(coverage, "reads_failed") == 1 && num(coverage, "reads_fetched") >= 5, "attempted and fetched are told apart");
    check_citations(ref, big.payload);
    const auto plain = read_all(ref, "records", 8192);
    check(plain.pages <= 6 && plain.records.size() <= 128 && count(plain, "claim") > 0, "resident client limits");
    if (demo) {
        std::cout << coverage_line(coverage) << "\nfetched " << num(coverage, "reads_fetched") << ", failed "
                  << num(coverage, "reads_failed") << ", evidence bytes " << num(coverage, "evidence_bytes")
                  << ", quotations omitted " << num(coverage, "claims_omitted") << ", claims kept " << count(plain, "claim")
                  << ", sources " << count(plain, "source") << "\n";
        for (const auto& x : coverage.records)
            if (str(x, "type") == "selection") std::cout << "  " << str(x, "fetch") << " / " << str(x, "reason") << " " << str(x, "title") << "\n";
    }

    // Offline: nothing is sent, whatever the phrasing.
    const auto offline = call("ask", {{"question", phrasings[2]}}, "offline");
    check(!offline.ok && raw_state(call("detail", {{"ref", ref_of(offline)}, {"view", "coverage"}}).payload) == "refused-offline", "offline");
    {
        const ext::ScopedCaller other("another-host");
        check(raw_state(call("detail", {{"ref", ref}, {"view", "coverage"}}).payload) == "unknown-ref", "foreign caller refused");
    }
    std::filesystem::remove_all(dir);
    std::cout << (ok ? "PASS" : "FAIL") << " research phrasings and budgets\n";
    return ok ? 0 : 1;
}

// Source selection and per-part evidence coverage (view=coverage of nanshe.research-detail/1),
// through the registry. SYNTHETIC pages: versions and identifiers are invented, so this shows
// the accounting, not the truth of anything. Run with --demo to print the payloads.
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
static const JsonValue* part(const Read& r, const std::string& need) {
    for (const auto& x : r.records)
        if (str(x, "type") == "coverage" && str(x, "need") == need) return &x;
    return nullptr;
}
static std::string moved(const Read& r, const std::string& need) {
    const auto* p = part(r, need);
    return p ? str(*p, "before") + " -> " + str(*p, "after") : std::string("absent");
}

int main(int argc, char** argv) {
    demo = argc > 1 && std::string(argv[1]) == "--demo";
    const auto dir = std::filesystem::temp_directory_path() / ("nanshe-coverage-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    state = dir.string();
    check(ext::register_online_research(nanshe::research_test::fixture_run), "registers");
    const ext::ScopedCaller host("test-host");
    reg::set_extension_enabled(state, ext::kId, true);

    const std::string question = "Compare SDL2 and SDL3 in rendering, input handling, API compatibility and migration requirements.";
    const auto first = call("ask", {{"question", question}, {"online", "1"}}, "composite question: compatible short result");
    const std::string ref = ref_of(first);
    check(first.ok && first.payload.size() <= 768 && ref.size() == 7, "short result and reference");
    check(first.payload.find("Not found: migration requirements") != std::string::npos, "short result names the gap");
    call("detail", {{"ref", ref}, {"view", "coverage"}, {"max_bytes", "8192"}}, "coverage view: parts, then why each candidate was used or not");

    const auto coverage = read_all(ref, "coverage", 8192);
    check(count(coverage, "coverage_summary") == 1 && count(coverage, "coverage") == 6, "two subjects and four aspects");
    check(moved(coverage, "input handling") == "missing -> supported-by-source", "follow-up closed the first gap");
    check(moved(coverage, "migration requirements") == "missing -> missing", "unanswered part stays unanswered");
    check(moved(coverage, "API compatibility") == "conflicting -> conflicting", "disagreement is preserved");
    std::map<std::string, std::size_t> reasons;
    std::set<std::string> digests_wanted;
    for (const auto& r : coverage.records)
        if (str(r, "type") == "selection") {
            ++reasons[str(r, "reason")];
            if (str(r, "reason") == "cited") digests_wanted.insert(str(r, "source"));
        }
    check(reasons["cited"] >= 4 && reasons["duplicate-text"] == 1 && reasons["off-topic"] == 1 && reasons["source-budget"] >= 1,
          "selection and exclusion reasons");

    // The default records, as existing consumers read them: same sources, claims and digests.
    const auto plain = read_all(ref, "records", 8192);
    check(plain.pages <= 6 && plain.records.size() <= 128, "within the resident client's page and record limits");
    check(count(plain, "coverage") == 0 && count(plain, "selection") == 0 && count(plain, "coverage_summary") == 0, "default records unchanged in kind");
    check(count(plain, "conflict") == 2, "both disagreements kept");
    std::set<std::string> sources, urls;
    for (const auto& r : plain.records)
        if (str(r, "type") == "source") {
            sources.insert(str(r, "id"));
            urls.insert(str(r, "url"));
            check(str(r, "sha256").size() == 64, "content digest");
        }
    check(sources == digests_wanted, "coverage cites exactly the retrievable sources");
    check(!urls.count("https://en.wikipedia.org/wiki/SDL3_rendering_mirror") && !urls.count("https://en.wikipedia.org/wiki/Bread"),
          "no duplicate or off-topic citation");
    for (const auto& r : plain.records) if (str(r, "type") == "claim") check(sources.count(str(r, "source")) == 1, "claim cites a source");

    // Bounded at the smallest page size, too.
    check(read_all(ref, "coverage", 1500).records.size() == coverage.records.size(), "same records in small pages");
    const auto one = call("detail", {{"ref", ref}, {"view", "coverage"}, {"max_bytes", "1500"}});
    const auto token = str(parse(one.payload), "next_page");
    check(!token.empty() && raw_state(call("detail", {{"ref", ref}, {"page", token}}).payload) == "invalid-page",
          "a coverage page token does not page the other view");

    const auto full = call("detail", {{"ref", ref}});
    check(full.ok && full.payload.find("\"coverage\":[") != std::string::npos && full.payload.find("\"selection\":[") != std::string::npos &&
          full.payload.find("nanshe.online-research/2") != std::string::npos, "stored result carries both");

    // Too many aspects: the rest are reported as never searched, not silently dropped.
    const auto many = call("ask", {{"question", "Compare SDL2 and SDL3 in rendering, input handling, API compatibility, migration "
                                               "requirements, audio, licensing and performance."}, {"online", "1"}}, "more aspects than the limit");
    const auto wide = read_all(ref_of(many), "coverage", 8192);
    check(moved(wide, "licensing") == "not-checked -> not-checked" && moved(wide, "performance") == "not-checked -> not-checked",
          "over-limit aspects are not-checked");
    check(many.payload.find("Not searched: licensing; performance") != std::string::npos, "short result says what was not searched");

    // Reference scope: another host client and a new turn get nothing.
    {
        const ext::ScopedCaller other("another-host");
        check(raw_state(call("detail", {{"ref", ref}, {"view", "coverage"}}, "another caller").payload) == "unknown-ref", "foreign caller refused");
    }
    // Cancellation during retrieval: no evidence, no coverage.
    {
        std::string cancelled_ref;
        {
        int polls = 0;
        ext::ScopedStopCheck stop([&] { return ++polls > 8; });
        const auto cancelled = call("ask", {{"question", "Compare SDL2 and SDL3 in rendering, input handling and audio. Read slowly."},
                                            {"online", "1"}}, "cancelled during retrieval");
        check(!cancelled.ok && cancelled.payload.find("SDL3_") == std::string::npos, "cancelled: no evidence returned");
        cancelled_ref = ref_of(cancelled);
        }
        const auto kept = read_all(cancelled_ref, "coverage", 8192);   // after the stop scope ended
        check(count(kept, "coverage") == 0 && count(kept, "selection") == 0, "no coverage from cancelled research");
    }
    // Evidence made inside one turn scope is gone when it ends.
    {
        std::string turn_ref;
        {
            const ext::ScopedCaller none("");
            const ext::ScopedStopCheck turn([] { return false; });
            turn_ref = ref_of(call("ask", {{"question", question}, {"online", "1"}}));
        }
        check(raw_state(call("detail", {{"ref", turn_ref}, {"view", "coverage"}}, "earlier turn's reference").payload) == "unknown-ref",
              "cross-turn refusal");
    }
    std::filesystem::remove_all(dir);
    std::cout << (ok ? "PASS" : "FAIL") << " research coverage\n";
    return ok ? 0 : 1;
}

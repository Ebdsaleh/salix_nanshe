// Multi-source investigation: planning, evidence, disagreement, gaps, the single follow-up,
// bounds, offline and cancellation, over SYNTHETIC pages (OnlineResearchFixtureRunner.h).
#include "OnlineResearchFixtureRunner.h"
#include <research/Json.h>
#include <iostream>
using namespace nanshe;
namespace ext = nanshe::online_research_extension;

static bool ok = true;
static void check(bool pass, const char* what) { if (!pass) { std::cerr << "FAIL: " << what << "\n"; ok = false; } }
static bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

static ext::Response run(const std::string& question, bool online = true, bool stop = false, ext::Mode mode = ext::Mode::Auto) {
    ext::Request r;
    r.op = ext::Operation::Research;
    r.question = question;
    r.allow_online = online;
    r.mode = mode;
    std::atomic<bool> cancelled{stop};
    return research_test::fixture_run(r, cancelled, {});
}

int main() {
    const std::string compare = "Compare SDL2 and SDL3, explain their important API differences, and identify "
                                "which changes could affect an existing SDL2 game.";
    const auto plan = research::plan_investigation(compare);
    check(plan.composite && plan.subjects == std::vector<std::string>({"SDL2", "SDL3"}), "subjects");
    check(plan.queries.size() == 4 && plan.needs.size() == 4, "bounded plan with API and migration needs");
    check(research::plan_investigation("SDL2 vs SDL3 performance?").subjects.size() == 2, "versus form");
    check(research::plan_investigation("What changed in Vulkan memory allocation; how does Direct3D fence "
                                       "synchronisation work?").needs.size() == 2, "multi-part question");
    for (const char* simple : {"What is the latest SDL release?", "Nanshe, what's the latest SDL release, and what changed?",
                               "latest news", "what is the difference?", "Compare https://a.example/x and https://b.example/y"})
        check(!research::plan_investigation(simple).composite, "simple question stays single");
    std::string many = "compare A1 and B2 api migration performance licence release";
    check(research::plan_investigation(many).queries.size() <= research::kMaxInitialQueries, "query cap");

    auto r = run(compare);
    research::JsonValue v;
    std::string why;
    check(r.exit_code == 0 && research::parse_json(r.json, v, why), "investigation succeeds with valid JSON");
    check(has(r.json, "\"payload\":\"nanshe.online-research/2\"") && has(r.json, "\"performed\":true"), "versioned, one follow-up");
    check(has(r.json, "latest version of SDL3") && has(r.json, "status in SDL3 of SDL_FixtureCopy()"), "disagreements reported");
    check(!has(r.json, "status in SDL2"), "a change between versions is not a dispute");
    check(has(r.json, "\"gaps\":[]") && has(r.json, "\"sha256\":\"") && has(r.json, "\"retrieved\":\"20"), "provenance");
    check(has(r.json, "DISAGREEMENT") && has(r.json, "\"allowed_citations\":[1,2,3,4]"), "synthesis prompt");
    check(r.text.size() <= ext::kCoreInputBytes - compare.size() - ext::kCoreFramingBytes && has(r.text, "Sources disagree") &&
          has(r.text, "https://en.wikipedia.org/wiki/SDL3_notes"), "short result fits beside the question and keeps links");

    const std::string longer = compare + " " + std::string(600, 'x');
    check(run(longer, true, false, ext::Mode::Multi).text.size() <= ext::kCoreInputBytes - longer.size() - ext::kCoreFramingBytes,
          "text budget shrinks with a long question");

    r = run("Compare SDL2 and SDL3 and identify migration impact for an existing game.");
    check(has(r.json, "\"reason\":\"missing: migration impact\"") && has(r.json, "SDL3 migration guide") && has(r.json, "\"gaps\":[]"),
          "follow-up fills a gap");
    r = run("Compare SDL2 and SDL3 performance.");
    check(r.exit_code == 0 && has(r.json, "\"gaps\":[\"performance\"]") && has(r.text, "Not found: performance"), "missing evidence stated");
    r = run("Compare ZorpLib and FlubLib licensing.");
    check(r.exit_code != 0 && has(r.json, "\"sources\":[]") && r.text.empty(), "no evidence, no comparison");

    r = run(compare, false);
    check(r.exit_code == 2 && has(r.json, "\"outcome\":\"offline\"") && has(r.json, "\"queries\":[]"), "offline sends nothing");
    r = run(compare, true, true);
    check(r.exit_code == 2 && has(r.json, "\"outcome\":\"cancelled\"") && has(r.json, "\"sources\":[]"), "cancelled returns no evidence");
    r = run("password: hunter2. Compare SDL2 and SDL3 performance.");
    check(has(r.json, "refused-sensitive") && !has(r.json, "hunter2"), "credential never sent or echoed");
    r = run(compare, true, false, ext::Mode::Single);
    check(has(r.json, "\"payload\":\"nanshe.online-research/1\""), "single mode keeps the M02 shape");

    if (ok) std::cout << "PASS multi-source investigation\n";
    return ok ? 0 : 1;
}

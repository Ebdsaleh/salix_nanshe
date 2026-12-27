// Multi-source investigation: planning, evidence, disagreement, gaps, the single follow-up,
// bounds, offline and cancellation, over SYNTHETIC pages (OnlineResearchFixtureRunner.h).
#include "OnlineResearchFixtureRunner.h"
#include <research/Json.h>
#include <cli/LiveReadingPort.h>
#include <iostream>
#include <thread>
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

    // M07 phrasings, and things that only look like comparisons.
    auto parts = [](const std::string& q) {
        const auto p = research::plan_investigation(q);
        std::string out;
        for (const auto& s : p.subjects) out += s + "/";
        for (const auto& n : p.needs) if (n.about.empty()) out += n.label + ";";
        return out;
    };
    check(parts("SDL2 vs. SDL3 for input handling") == "SDL2/SDL3/input handling;", "versus with abbreviation and one aspect");
    check(parts("How does SDL2 compare to SDL3 in terms of performance and licensing?") == "SDL2/SDL3/performance;licensing;", "how compare");
    check(parts("How does SDL3 differ from SDL2?") == "SDL3/SDL2/differences;", "differ from");
    check(parts("Compare the performance and licensing of SDL2 and SDL3") == "SDL2/SDL3/performance;licensing;", "aspects before things");
    check(parts("Compare rendering, audio and input between SDL2 and SDL3") == "SDL2/SDL3/rendering;audio;input;", "between");
    check(parts("Advantages and disadvantages of SDL2 or SDL3") == "SDL2/SDL3/advantages;drawbacks;", "pros and cons");
    check(parts("Can you compare and contrast Vulkan and OpenGL?") == "Vulkan/OpenGL/differences;", "compare and contrast");
    for (const char* q : {"How do I compare two strings in C++?", "How do I install SDL2 and SDL3 side by side?",
                          "What happened between 2020 and 2024?", "How does it differ from the old one?"})
        check(research::plan_investigation(q).subjects.empty(), "not a comparison of two things");
    check(research::without_citation_marks("a [12] b[3] [x] [") == "a (12) b(3) [x] [", "citation marks neutralised");
    {   // Time runs out after the first batch is read: unread parts are not reported as missing.
        ext::Request request;
        const auto slow = [&](std::chrono::milliseconds budget, std::chrono::milliseconds pause) {
            research_test::World world;
            world.dns["en.wikipedia.org"] = {"185.15.59.224"};
            const std::string q = "Compare SDL2 and SDL3 in rendering, input handling, API compatibility and migration requirements.";
            research_test::serveCoverage(world, q);
            salix::datapacket::SteadyClock clock;
            auto keys = net::make_session_attestation(clock);
            salix::datapacket::NonceLedger ledger(clock, salix::datapacket::ReplayPolicy{});
            net::OnlineGate gate;
            net::LiveReadingFetcher fetcher(gate, *keys.signer, clock);
            fetcher.set_factories_for_test(
                [&](const std::atomic<bool>&) { return std::make_unique<research_test::ScriptedResolver>(world); },
                [&](const salix::datapacket::IMonotonicClock&, const std::atomic<bool>&, const net::TransportSettings&) {
                    return std::make_unique<research_test::ScriptedTransport>(world);
                });
            cli::LiveReadingPort port(gate, fetcher);
            research::ResearchSession session(port, *keys.verifier, ledger);
            session.set_provider(research::make_wikipedia_provider("en"));
            gate.enable();
            std::atomic<bool> stop{false};
            bool paused = false;
            const auto progress = [&](const std::string& note) {
                if (!paused && note.rfind("reading", 0) == 0) { paused = true; std::this_thread::sleep_for(pause); }
            };
            return research::run_investigation(session, q, true, stop, progress, std::chrono::steady_clock::now() + budget);
        };
        const auto late = slow(std::chrono::milliseconds(2000), std::chrono::milliseconds(2100));
        check(late.time_limited && late.fetched >= 1 && late.fetched <= 3 && late.not_attempted >= 1, "time limit recorded");
        bool unread = false, orphan = false;
        for (const auto& row : late.coverage) {
            unread = unread || row.after == "not-checked";
            for (const unsigned n : row.sources) {
                bool found = false;
                for (const auto& src : late.sources) found = found || src.number == n;
                orphan = orphan || !found;
            }
        }
        if (!(unread && !orphan)) {
            for (const auto& row : late.coverage) std::cerr << row.need << "=" << row.after << " ";
            std::cerr << "\n";
            for (const auto& c : late.selection) std::cerr << c.reason << "/" << c.fetch << " " << c.title << " | " << (c.aspects.empty() ? "" : c.aspects[0]) << "\n";
        }
        check(unread && !orphan, "unread parts are not-checked and nothing cites an absent source");
        const auto none = slow(std::chrono::milliseconds(-1), std::chrono::milliseconds(0));
        check(none.time_limited && none.queries.empty() && none.sources.empty(), "no time, no search");
        for (const auto& row : none.coverage) check(row.after == "not-checked", "nothing searched is not-checked");
    }

    if (ok) std::cout << "PASS multi-source investigation\n";
    return ok ? 0 : 1;
}

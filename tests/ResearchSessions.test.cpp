// Session isolation of research evidence: test and runnable two-session demonstration.
// SYNTHETIC pages: versions and identifiers are invented. Run with --demo to see each call.
#include <extensions/online_research/ResearchEvidence.h>
#include "OnlineResearchFixtureRunner.h"
#include <cstdlib>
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
static void say(const std::string& line) { if (demo) std::cout << line << "\n"; }
static ext::EvidencePage page(const char* who, const ext::ResearchCall& call, const std::string& ref,
                              const std::string& token = {}, std::size_t max = 1500) {
    const auto p = ext::research_page(call, ref, token, max);
    check(p.payload.size() <= max, "page within max_bytes");
    say(std::string(who) + " detail ref=" + ref + (token.empty() ? "" : " page=" + token) + " -> " + p.state +
        (p.ok ? " (" + std::to_string(p.payload.size()) + " bytes, " + (p.complete ? "complete" : "more") + ")" : ""));
    return p;
}
struct Collected { std::set<std::string> ids, urls, claim_sources, source_ids; std::size_t pages = 0; std::string first_token, all; };
static Collected collect(const char* who, const ext::ResearchCall& call, const std::string& ref) {
    Collected c;
    std::string token;
    do {
        const auto p = page(who, call, ref, token);
        check(p.ok, "own page");
        if (!p.ok) break;
        JsonValue v;
        std::string why;
        check(nanshe::research::parse_json(p.payload, v, why), "page is JSON");
        if (const auto* records = v.get("records"))
            for (const auto& r : records->items) {
                const auto text = [&](const char* key) { const auto* s = r.str(key); return s ? *s : std::string(); };
                c.ids.insert(text("id"));
                if (text("type") == "source") {
                    c.source_ids.insert(text("id"));
                    c.urls.insert(text("url"));
                    check(!text("title").empty() && !text("retrieved").empty() && text("sha256").size() == 64, "provenance kept");
                }
                if (text("type") == "claim") c.claim_sources.insert(text("source"));
            }
        c.all += p.payload;
        token = p.next_page;
        if (c.first_token.empty()) c.first_token = token;
        check(p.complete == token.empty(), "token until complete");
    } while (!token.empty() && ++c.pages < 32);
    ++c.pages;
    return c;
}
static std::string self;
static int restarted(const std::string& state, const std::string& ref) {
    const std::string quoted = "\"" + self + "\" --after-restart \"" + state + "\" " + ref + (demo ? " --demo" : "");
#ifdef _WIN32
    return std::system(("\"" + quoted + "\"").c_str());
#else
    return std::system(quoted.c_str());
#endif
}

int main(int argc, char** argv) {
    self = argv[0];
    for (int i = 1; i < argc; ++i) demo = demo || std::string(argv[i]) == "--demo";
    if (argc > 3 && std::string(argv[1]) == "--after-restart") {   // a new process, same state
        ext::register_online_research(nanshe::research_test::fixture_run);
        const ext::ScopedCaller a("resident:A");
        const auto p = page("A (new process)", {argv[2], "chat-1"}, argv[3]);
        std::cout.flush();
        return !p.ok && p.state == "unknown-ref" ? 0 : 1;
    }
    const auto dir = std::filesystem::temp_directory_path() / ("nanshe-sessions-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    const std::string state = dir.string();
    check(ext::register_online_research(nanshe::research_test::fixture_run), "registers");
    // Two sessions of one host, sharing the state directory and even the session label.
    const ext::ResearchCall call{state, "chat-1"};
    const std::string qa = "Compare the latest SDL2 and SDL3, explain their important API differences, "
                           "and identify which changes could affect an existing SDL2 game.";
    const std::string qb = "What is the latest SDL release?";

    reg::set_extension_enabled(state, ext::kId, false);
    {
        const ext::ScopedCaller a("resident:A");
        check(ext::research_ask(call, qa, true).status == "refused", "disabled ask");
        check(page("A, disabled", call, "1").state == "refused", "disabled detail");
    }
    reg::set_extension_enabled(state, ext::kId, true);
    std::string ref_a, ref_b, token_a, token_b;
    Collected got_a, got_b;
    {
        const ext::ScopedCaller a("resident:A");
        const auto offline = ext::research_ask(call, qa, false);
        check(!offline.ok && page("A, offline", call, offline.ref).state == "refused-offline", "network not authorised");
        const auto r = ext::research_ask(call, qa, true);
        check(r.ok && r.text.size() <= 768 && !r.ref.empty(), "A short result");
        ref_a = r.ref;
        say("A asks: " + qa + "\n" + r.text);
    }
    {
        const ext::ScopedCaller b("resident:B");
        const auto r = ext::research_ask(call, qb, true);
        check(r.ok && !r.ref.empty() && r.ref != ref_a, "B short result");
        ref_b = r.ref;
        say("B asks: " + qb + "\n" + r.text);
    }
    {
        const ext::ScopedCaller a("resident:A");
        got_a = collect("A", call, ref_a);
        token_a = got_a.first_token;
        check(got_a.pages >= 3 && !token_a.empty(), "A has several pages");
        for (const auto& s : got_a.claim_sources) check(got_a.source_ids.count(s) == 1, "citation mapping across pages");
        check(page("A, B's reference", call, ref_b).state == "unknown-ref", "A cannot read B");
    }
    {
        const ext::ScopedCaller b("resident:B");
        got_b = collect("B", call, ref_b);
        token_b = got_b.first_token;
        check(got_a.all != got_b.all && got_b.all.find("resident:A") == std::string::npos, "different evidence");
        const auto guessed = page("B, A's reference", call, ref_a);
        check(!guessed.ok && guessed.state == "unknown-ref" && guessed.payload.find("SDL") == std::string::npos, "foreign reference");
        for (int delta = -3; delta <= 3; ++delta) {
            const auto n = std::to_string(std::stol(ref_b) + delta);
            if (n != ref_b) check(!ext::research_page(call, n).ok, "guessed numbers give nothing");
        }
        const auto copied = page("B, A's cursor on own reference", call, ref_b, token_a);
        check(!copied.ok && copied.state == "invalid-page", "copied cursor");
        check(!page("B, A's reference and cursor", call, ref_a, token_a).ok, "copied reference and cursor");
        check(page("B, forged cursor", call, ref_b, "p1.1.0.0000000000000000").state == "invalid-page", "forged cursor");
        check(page("B, invalid reference", call, "0").state == "unknown-ref", "invalid reference");
        check(!page("B, another label", {state, "chat-2"}, ref_b).ok, "label is part of the scope");
        std::filesystem::create_directories(dir / "other");
        reg::set_extension_enabled(state + "/other", ext::kId, true);    // so the refusal is the scope's
        check(page("B, another state directory", {state + "/other", "chat-1"}, ref_b).state == "unknown-ref",
              "state is part of the scope");
    }
    // A session string without a host scope is not a credential.
    check(page("no host scope", call, ref_a).state == "no-caller", "label alone reads nothing");
    {
        const auto r = ext::research_ask(call, qb, true);
        check(r.ok && !r.ref.empty() && page("no host scope, own ask", call, r.ref).state == "no-caller", "nothing kept");
    }
    // Without an identity, a host turn scope confines evidence to that turn.
    {
        std::string turn_ref;
        {
            ext::ScopedStopCheck turn([] { return false; });
            turn_ref = ext::research_ask(call, qa, true).ref;
            check(page("turn 1", call, turn_ref).ok, "same turn");
            {
                ext::ScopedStopCheck other([] { return false; });
                check(!page("nested turn", call, turn_ref).ok, "another turn");
            }
        }
        ext::ScopedStopCheck next([] { return false; });
        check(page("turn 2", call, turn_ref).state == "unknown-ref", "dropped with its turn");
    }
    {
        const ext::ScopedCaller a("resident:A");
        int polls = 0;
        {
            ext::ScopedStopCheck stop([&] { return polls++ >= 4; });
            const auto p = page("A, cancelled during retrieval", call, ref_a, {}, 8192);
            check(!p.ok && p.state == "cancelled-retrieval" && p.payload.find("\"claim\"") == std::string::npos, "cancelled retrieval");
        }
        check(page("A, after cancel", call, ref_a).ok, "still there after cancel");
    }
    // One busy session cannot push out another's evidence.
    {
        const ext::ScopedCaller b("resident:B");
        for (std::size_t i = 0; i < ext::kEvidenceTotal + 4; ++i) ext::research_ask(call, qb, true);
        check(page("B, its evicted result", call, ref_b).state == "expired", "per-scope bound");
    }
    {
        const ext::ScopedCaller a("resident:A");
        check(page("A, after B's burst", call, ref_a).ok, "A kept");
    }
    check(restarted(state, ref_a) == 0, "nothing survives a restart");
    ext::end_caller("resident:A");
    {
        const ext::ScopedCaller a("resident:A");
        check(page("A, after end_caller", call, ref_a).state == "expired", "connection closed");
        ext::set_evidence_ttl_ms(20);
        const auto brief = ext::research_ask(call, qb, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        check(page("A, after lifetime", call, brief.ref).state == "expired", "lifetime");
        ext::set_evidence_ttl_ms(ext::kDefaultEvidenceTtlMs);
    }
    // Storage bounds, on the store itself.
    {
        auto big = std::make_shared<ext::Evidence>();
        big->question.assign(ext::kEvidenceEntryBytes + 1, 'x');
        ext::StoredResult out;
        const auto ref = ext::keep_evidence("s", {big, {}, 0, 0, "o"});
        check(ext::find_evidence("s", ref, out) == ext::Lookup::Unknown, "oversized entry not kept");
        big->question.assign(ext::kEvidenceEntryBytes - 64, 'x');
        std::vector<std::string> refs;
        for (int i = 0; i < 8; ++i) refs.push_back(ext::keep_evidence("s" + std::to_string(i), {big, {}, 0, 0, "o"}));
        std::size_t kept = 0;
        for (int i = 0; i < 8; ++i) kept += ext::find_evidence("s" + std::to_string(i), refs[i], out) == ext::Lookup::Found;
        check(kept > 0 && kept * (ext::kEvidenceEntryBytes - 64) <= ext::kEvidenceTotalBytes, "total bytes bounded");
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    if (ok) std::cout << "PASS research sessions (SYNTHETIC)\n";
    return ok ? 0 : 1;
}

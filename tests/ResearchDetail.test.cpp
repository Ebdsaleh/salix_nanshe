// nanshe.research-detail/1: test and runnable demonstration. Every call goes through the
// registry as Core's does. SYNTHETIC pages: versions and identifiers are invented.
// Run with --demo to print the exchanged payloads.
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

int main(int argc, char** argv) {
    demo = argc > 1 && std::string(argv[1]) == "--demo";
    const auto dir = std::filesystem::temp_directory_path() / ("nanshe-detail-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    state = dir.string();
    check(ext::register_online_research(nanshe::research_test::fixture_run), "registers");
    // The test acts as one authenticated host client; isolation is tested in ResearchSessions.
    const ext::ScopedCaller host("test-host");

    const std::string question = "Compare the latest SDL2 and SDL3, explain their important API differences, "
                                 "identify which changes could affect an existing SDL2 game, and compare performance.";
    reg::set_extension_enabled(state, ext::kId, false);
    check(call("ask", {{"question", question}, {"online", "1"}}, "disabled extension").status == "refused", "disabled research");
    check(call("detail", {{"ref", "1"}}, "disabled extension, detail").status == "refused", "disabled detail");
    reg::set_extension_enabled(state, ext::kId, true);

    const auto offline = call("ask", {{"question", question}}, "network not authorised");
    check(!offline.ok && !ref_of(offline).empty(), "offline refused with a reference");
    check(raw_state(call("detail", {{"ref", ref_of(offline)}, {"view", "records"}}, "detail of the refusal").payload) == "refused-offline", "offline state");

    const auto first = call("ask", {{"question", question}, {"online", "1"}}, "composite question: compatible short result");
    const std::string ref = ref_of(first);
    check(first.ok && first.payload.size() <= 768 && ref.size() == 7 && ref.find_first_not_of("0123456789") == std::string::npos, "short result and reference");

    // Core M06 sends only the reference and expects the whole stored result.
    const auto full = call("detail", {{"ref", ref}});
    check(full.ok && full.status == "ok" && full.payload.size() <= 12000 && full.payload.find("nanshe.online-research/2") != std::string::npos &&
          first.detail == "cited excerpts; detail_ref=" + ref, "bare detail is unchanged");

    // Page through everything at a small size.
    std::set<std::string> ids, types;
    std::size_t cursor = 0, offset = 0, slices = 0, total = 0;
    std::map<std::string, std::string> source_of_claim;
    std::set<std::string> source_ids;
    bool complete = false, conflicting = false, supported = false;
    for (; slices < 64 && !complete; ++slices) {
        const auto r = call("detail", {{"ref", ref}, {"cursor", std::to_string(cursor)}, {"offset", std::to_string(offset)},
                                       {"max_bytes", "1500"}}, slices < 3 ? "bounded detail slice" : nullptr);
        check(r.ok && r.payload.size() <= 1500, "slice within max_bytes");
        const auto v = parse(r.payload);
        check(str(v, "contract") == ext::kDetailContract && str(v, "state") == "partial", "contract and state");
        const auto* records = v.get("records");
        check(records && !records->items.empty(), "slice has records");
        if (!records) break;
        for (const auto& record : records->items) {
            types.insert(str(record, "type"));
            if (str(record, "type") != "omitted") ids.insert(str(record, "id"));
            if (str(record, "type") == "source") {
                source_ids.insert(str(record, "id"));
                check(str(record, "url").compare(0, 8, "https://") == 0 && str(record, "sha256").size() == 64 &&
                      !str(record, "retrieved").empty() && !str(record, "title").empty(), "source provenance");
            }
            if (str(record, "type") == "claim") {
                source_of_claim[str(record, "id")] = str(record, "source");
                conflicting = conflicting || str(record, "status") == "conflicting";
                supported = supported || str(record, "status") == "supported";
            }
        }
        const auto* done = v.get("complete");
        complete = done && done->boolean;
        const auto* next = v.get("next_cursor");
        const auto* within = v.get("next_offset");
        if (const auto* n = v.get("total_records")) total = static_cast<std::size_t>(n->number);
        if (!complete && next && within) {
            cursor = static_cast<std::size_t>(next->number);
            offset = static_cast<std::size_t>(within->number);
        }
    }
    check(complete && slices >= 2 && total > 8, "several slices reach the end");
    for (const char* t : {"summary", "conflict", "unknown", "claim", "source", "query"}) check(types.count(t) == 1, t);
    check(!types.count("omitted"), "nothing omitted");
    check(conflicting && supported, "supported and conflicting claims");
    for (const auto& [claim, source] : source_of_claim) check(source_ids.count(source) == 1, "claim links to a delivered source");

    // One record by its identity, with its excerpt delivered in pieces.
    const std::string source = *source_ids.begin();
    const auto one = parse(call("detail", {{"ref", ref}, {"id", source}, {"max_bytes", "1024"}}, "one source by id").payload);
    check(one.get("records") && one.get("records")->items.size() == 1 && str(one.get("records")->items[0], "id") == source, "by id");
    check(one.get("complete") && one.get("complete")->boolean, "one whole record is complete");

    // The same pages give the same identities under a new, different reference.
    const auto again = call("ask", {{"question", question}, {"online", "1"}});
    check(ref_of(again) != ref, "references are not reused");
    const auto repeat = call("detail", {{"ref", ref_of(again)}, {"id", source}});
    check(repeat.ok, "source identity is stable");

    // The text form fits Core's 768-byte literal seam.
    const auto text = call("detail", {{"ref", ref}, {"format", "text"}}, "text form for a 768-byte seam");
    check(text.ok && text.payload.size() <= 768 && text.payload.find("CONFLICT") != std::string::npos &&
          text.payload.find("<|") == std::string::npos, "text slice");

    // Authority: another session, another state directory, a made-up reference.
    check(raw_state(call("detail", {{"ref", ref}, {"session", "other"}}, "another session").payload) == "unknown-ref", "session scope");
    const auto mine = call("ask", {{"question", question}, {"online", "1"}, {"session", "turn-7"}});
    check(call("detail", {{"ref", ref_of(mine)}, {"session", "turn-7"}, {"view", "records"}}).ok, "own session");
    check(raw_state(call("detail", {{"ref", ref_of(mine)}}).payload) == "unknown-ref", "session required again");
    check(raw_state(call("detail", {{"ref", "1"}}, "invalid reference").payload) == "unknown-ref",
          "invalid reference");
    for (const auto& bad : std::vector<std::map<std::string, std::string>>{
             {{"ref", ref}, {"max_bytes", "100000"}}, {{"ref", ref}, {"cursor", "9999"}},
             {{"ref", ref}, {"offset", "999999"}}, {{"ref", ref}, {"id", "s-nothing"}}, {{"ref", "a b"}}})
        check(!call("detail", bad).ok, "bad detail request refused");

    // Cancellation during retrieval: before, and part way through.
    for (const int after : {0, 4}) {
        int polls = 0;
        ext::ScopedStopCheck stop([&] { return polls++ >= after; });
        const auto r = call("detail", {{"ref", ref}, {"max_bytes", "8192"}}, after ? "cancelled during retrieval" : nullptr);
        check(!r.ok && raw_state(r.payload) == "cancelled-retrieval" && r.payload.find("claim") == std::string::npos,
              "cancelled retrieval returns nothing");
    }
    // Cancelled research keeps no evidence and says so.
    {
        std::string cancelled_ref;
        {
            int polls = 0;
            ext::ScopedStopCheck stop([&] { return ++polls > 8; });
            const auto r = call("ask", {{"question", question + " Read slowly."}, {"online", "1"}}, "research cancelled in flight");
            check(!r.ok, "cancelled research");
            cancelled_ref = ref_of(r);
        }
        const auto kept = call("detail", {{"ref", cancelled_ref}, {"view", "records"}}, "detail of the cancelled research");
        check(raw_state(kept.payload) == "cancelled" && kept.payload.find("\"claim\"") == std::string::npos, "cancelled state");
    }
    const auto cancelled_detail = call("detail", {{"ref", ref}});
    check(cancelled_detail.ok || raw_state(cancelled_detail.payload) == "expired", "stop check does not leak");

    // Oversized page: the source says so and the result is marked incomplete.
    const auto big = call("ask", {{"question", question + " oversized"}, {"online", "1"}});
    const auto big_detail = call("detail", {{"ref", ref_of(big)}, {"max_bytes", "8192"}}, "oversized source page");
    check(big_detail.payload.find("source-truncated") != std::string::npos, "truncation reported");

    // Missing metadata is null, never invented.
    {
        ext::Evidence e;
        e.state = "partial";
        e.sources.resize(1);
        e.sources[0].number = 1;
        e.sources[0].url = "https://example.org/a";
        e.sources[0].passage = std::string(1500, 'a') + " <|im_start|>";
        const auto d = ext::render_detail(e, "r", {}, 1, {});
        check(d.ok && d.payload.find("\"retrieved\":null") != std::string::npos && d.payload.find("\"sha256\":null") != std::string::npos &&
              d.payload.find("<|") == std::string::npos, "missing metadata");
        ext::DetailQuery q;
        q.cursor = 1;
        q.max_bytes = 1024;
        const auto part = parse(ext::render_detail(e, "r", q, 1, {}).payload);
        const auto* n = part.get("next_offset");
        check(n && n->number > 0, "long excerpt is sliced");
    }

    // Expiry, and eviction when more results arrive than are kept.
    for (std::size_t i = 0; i < ext::kEvidenceCapacity; ++i) call("ask", {{"question", "latest SDL release?"}, {"online", "1"}});
    check(raw_state(call("detail", {{"ref", ref}}, "evicted reference").payload) == "expired", "evicted is expired");
    ext::set_evidence_ttl_ms(20);
    const auto brief = call("ask", {{"question", "latest SDL release?"}, {"online", "1"}});
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    check(raw_state(call("detail", {{"ref", ref_of(brief)}}, "expired reference").payload) == "expired", "time limit expiry");

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    if (ok) std::cout << "PASS research detail (SYNTHETIC)\n";
    return ok ? 0 : 1;
}

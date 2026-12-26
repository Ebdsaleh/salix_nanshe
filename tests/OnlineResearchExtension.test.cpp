// Request parsing, JSON encoding and the synthesis prompt budget of the online_research
// extension. Process-level behaviour is covered by integration/online_research/invoke_example.py.
#include <extensions/online_research/Registration.h>
#include <chrono>
#include <filesystem>
#include <thread>
#include <research/Json.h>
#include <iostream>
#include <sstream>
using namespace nanshe;
namespace ext = nanshe::online_research_extension;

static bool check(bool ok, const char* what) { if (!ok) std::cerr << "FAIL: " << what << "\n"; return ok; }

static bool parses(const std::vector<std::string>& args, const std::string& stdin_text, ext::Request& r) {
    std::istringstream in(stdin_text);
    std::string why;
    return ext::parse_request(args, in, r, why);
}

int main() {
    ext::Request r;
    bool ok = check(parses({"--", "research", "--query", "latest SDL?"}, "", r) && !r.allow_online &&
                    r.prompt_bytes == 1024, "defaults keep online off");
    ok = check(parses({"research", "--query-stdin", "--allow-online", "--deadline-ms", "500"}, "q\n", r) &&
               r.allow_online && r.question == "q" && r.deadline_ms == 500, "stdin query") && ok;
    for (const auto& bad : std::vector<std::vector<std::string>>{
             {}, {"--"}, {"run"}, {"research"}, {"research", "--query", ""}, {"research", "--query"},
             {"research", "--query", "q", "--provider", "evil"}, {"research", "--query", "q", "--online"},
             {"research", "--query", "q", "--deadline-ms", "999999"}, {"research", "--query", "q", "--prompt-bytes", "99"},
             {"research", "--query", std::string(1025, 'a')}, {"check", "--sources", "1"}, {"check", "--answer-stdin"}})
        ok = check(!parses(bad, "x", r), "bad request refused") && ok;

    const std::string nasty = "quote \" slash \\ newline\n tab\t ctl\x01 utf8 \xc3\xa9";
    research::JsonValue v;
    std::string why;
    ok = check(research::parse_json("{\"s\":" + ext::json_string(nasty) + "}", v, why) && v.str("s") && *v.str("s") == nasty,
               "JSON round trip") && ok;

    std::vector<research::Citation> sources(3);
    for (unsigned i = 0; i < 3; ++i) {
        sources[i].number = i + 1;
        sources[i].title = std::string(200, 't');
        for (int k = 0; k < 40; ++k) sources[i].passage += "SDL release line " + std::to_string(k) + " with <|control|> text. ";
    }
    for (const std::size_t budget : {std::size_t(512), std::size_t(1024), std::size_t(4096)}) {
        std::vector<unsigned> allowed;
        const std::string p = ext::synthesis_prompt("latest SDL release?", sources, budget, allowed);
        ok = check(!p.empty() && p.size() <= budget && !allowed.empty() && p.find("<|") == std::string::npos, "prompt within budget") && ok;
        for (const unsigned n : allowed) ok = check(p.find("[" + std::to_string(n) + "] ") != std::string::npos, "allowed numbers appear") && ok;
    }
    // Compact text Core can quote: bounded, cited, linked, inert.
    for (unsigned i = 0; i < 3; ++i) sources[i].url = "https://example.org/page" + std::to_string(i);
    const std::string compact = ext::compact_text("latest SDL release?", sources);
    ok = check(!compact.empty() && compact.size() <= 768 && compact.find("[1] ") != std::string::npos &&
               compact.find("https://example.org/page2") != std::string::npos, "compact text bounded and linked") && ok;
    for (auto& s : sources) s.passage = "SDL release <fim_prefix> <gh_x> \x01 note";
    const std::string inert = ext::compact_text("latest SDL release?", sources);
    ok = check(inert.find("<fim_") == std::string::npos && inert.find("<gh_") == std::string::npos &&
               inert.find('\x01') == std::string::npos, "compact text inert") && ok;
    sources[0].url = "https://example.org/" + std::string(2000, 'a');
    ok = check(ext::compact_text("q", {sources[0]}).empty(), "oversize link is never truncated") && ok;

    // Typed seam through Grok's registry: unregistered, disabled, typed args, cancel.
    namespace reg = nanshe::extensions;
    const auto dir = std::filesystem::temp_directory_path() /
                     ("nanshe-online-research-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const std::string state = dir.string();
    reg::ExtensionRequest ask;
    ask.id = ext::kId;
    ask.op = "ask";
    ask.state_dir = state;
    ask.args = {{"question", "latest SDL release?"}, {"workspace", "ignored"}};
    std::atomic<bool> stop{false};
    int calls = 0;
    bool saw_online = true;
    ok = check(reg::set_extension_enabled(state, ext::kId, true).ok && reg::invoke_extension(ask).status == "held",
               "unregistered is held") && ok;
    ok = check(ext::register_online_research([&](const ext::Request& q, const std::atomic<bool>& cancelled, const research::ProgressFn&) {
                   ++calls;
                   saw_online = q.allow_online;
                   for (int i = 0; i < 500 && q.question == "wait" && !cancelled.load(); ++i)
                       std::this_thread::sleep_for(std::chrono::milliseconds(10));
                   auto reply = ext::registry_result(cancelled.load() ? 2 : 0, "x", "stub");
                   if (reply.exit_code == 0) reply.text = "[1] stub\n";
                   return reply;
               }, &stop), "registers") && ok;
    reg::set_extension_enabled(state, ext::kId, false);
    ok = check(reg::invoke_extension(ask).status == "refused" && calls == 0, "disabled never runs") && ok;
    reg::set_extension_enabled(state, ext::kId, true);
    ok = check(reg::invoke_extension(ask).ok && calls == 1 && !saw_online, "online defaults off") && ok;
    ask.args["online"] = "yes";
    ok = check(reg::invoke_extension(ask).status == "error" && calls == 1, "bad online value") && ok;
    ask.args = {{"question", "latest SDL release?"}, {"shell", "rm"}};
    ok = check(reg::invoke_extension(ask).status == "error" && calls == 1, "unknown argument") && ok;
    ask.args = {{"question", "wait"}, {"online", "1"}};
    std::thread stopper([&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); stop.store(true); });
    const auto stopped = reg::invoke_extension(ask);
    stopper.join();
    ok = check(stopped.status == "held" && saw_online, "caller flag cancels a running call") && ok;
    stop.store(false);
    ask.args["deadline_ms"] = "100";
    ok = check(reg::invoke_extension(ask).status == "held", "deadline cancels") && ok;
    ask.args.erase("deadline_ms");
    {
        const auto caller = std::this_thread::get_id();
        bool on_caller = true;
        int polls = 0;
        ext::ScopedStopCheck scope([&] { on_caller = on_caller && std::this_thread::get_id() == caller; return ++polls > 3; });
        ok = check(reg::invoke_extension(ask).status == "held" && on_caller && polls > 3, "per-turn check polled on caller") && ok;
    }
    ask.args = {{"question", "latest SDL release?"}};
    ok = check(reg::invoke_extension(ask).ok, "stop check does not leak into the next call") && ok;
    ask.args["format"] = "xml";
    ok = check(reg::invoke_extension(ask).status == "error", "unknown format") && ok;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    if (ok) std::cout << "PASS online research extension contract\n";
    return ok ? 0 : 1;
}

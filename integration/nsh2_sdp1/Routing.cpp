#ifdef PACKET_NET
#include <extensions/online_research/Registration.h>
#ifdef CORE_ROUTE_FIXTURE
#include "OnlineResearchFixtureRunner.h"
#endif
#endif
#include "Turn.h"
#include <extensions/ExtensionApi.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <set>

namespace interop {
namespace ext = nanshe::extensions;
namespace fs = std::filesystem;
namespace {
std::string fold(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return s;
}
bool bounded(const fs::path &p) {
    return fs::is_regular_file(fs::symlink_status(p)) && fs::file_size(p) <= 16384;
}
// A malformed state must not fall back to the registry's first-run defaults.
bool validState(const fs::path &dir) {
    if (!fs::is_directory(fs::symlink_status(dir)) || !bounded(dir / "extensions.txt")) return false;
    std::ifstream in(dir / "extensions.txt");
    std::string id, flag;
    std::set<std::string> seen;
    if (!(in >> id) || id != "NSEXT1") return false;
    while (in >> id) {
        if (!(in >> flag) || (flag != "1" && flag != "0") || !seen.insert(id).second) return false;
    }
    return in.eof() && seen.count(ext::kLocalNotes) && seen.count(ext::kOnlineResearch);
}
}
Route plan(unsigned mask, const std::string &prompt) {
    if (!mask) return Route::Chat;
    auto s = fold(prompt);
    if (s == "list my notes") return Route::List;
    if (s.rfind("search my notes for ", 0) == 0) return Route::Search;
    for (char &c : s)
        if (c < 'a' || c > 'z') c = ' ';
    std::istringstream words(s);
    bool factual = false;
    while (words >> s) {
        if (s == "current" || s == "currently" || s == "latest" || s == "today" ||
            s == "web" || s == "online" || s == "news") return Route::Research;
        if (s == "who" || s == "when" || s == "where" || s == "what") factual = true;
    }
    return factual && (mask & 14) == 14 ? Route::Inspect : Route::Chat;
}
bool uncertain(const std::string &answer) {
    const auto s = fold(answer);
    return s.size() < 8 || s.find("don't know") != s.npos || s.find("not sure") != s.npos ||
           s.find("cannot verify") != s.npos || s.find("out of date") != s.npos;
}
std::string dispatchRoute(const Turn &turn, Route route, const std::string &prompt,
                          const std::atomic<bool> &cancel) try {
    const bool web = route == Route::Research;
    auto deny = [&](const std::string &why) {
        if (web && turn.researchStatus) turn.researchStatus(why);
        return std::string{};
    };
    if (cancel.load()) return {};
    if (web && !(turn.permissions & 4)) return deny("offline");
    if (!(turn.permissions & (web ? 2 : 1))) return deny("disabled");
    ext::ExtensionRequest req;
    req.state_dir = turn.extensionDir;
    if (!validState(req.state_dir)) return deny("invalid_state");
    req.id = web ? ext::kOnlineResearch : ext::kLocalNotes;
    ext::ExtensionRecord record;
    if (!ext::inspect_extension(req.state_dir, req.id, record)) return deny("unavailable");
    if (!record.enabled) return deny("disabled");
    if (!record.available) return deny("unavailable");
    if (web) {
        req.op = "ask";
        req.args = {{"question", prompt}, {"online", "1"}, {"deadline_ms", "12000"}};
    } else {
        if (!bounded(fs::path(req.state_dir) / "notes.txt")) return {};
        req.args["workspace"] = req.state_dir;
        if (route == Route::List) req.op = "list";
        else if (route == Route::Search) {
            req.op = "search";
            auto query = prompt.substr(sizeof("search my notes for ") - 1);
            if (query.empty() || query.size() > 128 || query.find_first_of("\r\n\t") != query.npos)
                return {};
            req.args["query"] = query;
        } else return {};
    }
    if (cancel.load()) return {};
#ifdef PACKET_NET
    const nanshe::online_research_extension::ScopedStopCheck stop([&cancel] { return cancel.load(); });
#endif
    const auto response = ext::invoke_extension(req);
    if (web && cancel.load()) return deny("cancelled");
    if (web && !response.ok) return deny(response.status == "held" ? "no_evidence" : "error");
    if (cancel.load() || !response.ok || response.status != "ok" || response.exit_code ||
        response.contract != ext::kContract || response.id != req.id || response.payload.empty() ||
        response.payload.size() > 768 || !literal(response.payload)) return deny("invalid_result");
    if (web) turn.researchStatus("cited");
    return "[" + req.id + "/" + req.op + "]\n" + response.payload;
} catch (const std::exception &) { return {}; }


#ifdef PACKET_NET
void registerResearch(Turn &turn) {
    namespace online = nanshe::online_research_extension;
#ifdef CORE_ROUTE_FIXTURE
    online::Runner runner = nanshe::research_test::fixture_run;
#else
    auto runner = online::live_runner();
#endif
    // Distinguish the fetcher's observed cancellation from a late client Stop.
    online::Runner observed = [&turn, runner = std::move(runner)](const auto &request,
            const auto &cancelled, const auto &progress) {
        auto response = runner(request, cancelled, progress);
        if (cancelled.load() && response.exit_code == 2)
            turn.researchStatus("runner_stopped");
        return response;
    };
    require(online::register_online_research(std::move(observed), nullptr, [&turn](const std::string &s) {
        // Never forward raw URLs, queries or page titles as control events.
        if (s.rfind("searching ", 0) == 0) turn.researchStatus("searching");
        if (s.rfind("reading ", 0) == 0) turn.researchStatus("reading");
    }));
}
#endif
} // namespace interop

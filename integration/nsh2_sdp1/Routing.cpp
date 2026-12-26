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
bool validState(const fs::path &dir, const std::string &required) {
    if (!fs::is_directory(fs::symlink_status(dir)) || !bounded(dir / "extensions.txt")) return false;
    std::ifstream in(dir / "extensions.txt");
    std::string id, flag;
    std::set<std::string> seen;
    if (!(in >> id) || id != "NSEXT1") return false;
    while (in >> id) {
        if (!(in >> flag) || (flag != "1" && flag != "0") || !seen.insert(id).second) return false;
    }
    return in.eof() && seen.count(required) && seen.count(ext::kLocalNotes) && seen.count(ext::kOnlineResearch);
}
// The controller supplies capabilities only. Only the operator's private state names a root.
bool workspaceRequest(ext::ExtensionRequest &req, Route route, const std::string &prompt,
                      unsigned permissions) {
    unsigned bit = 0;
    switch (route) {
    case Route::Overview: case Route::Lookup: req.id = ext::kProjectContext; bit = 64; break;
    case Route::Read: req.id = ext::kLocalFiles; bit = 32; break;
    case Route::Status: case Route::Log: req.id = ext::kGitWorkspace; bit = 128; break;
    case Route::Summary: case Route::Failures: req.id = ext::kBuildEvidence; bit = 256; break;
    default: return false;
    }
    if (!(permissions & bit)) return false;
    const auto state = fs::path(req.state_dir);
    const auto config = state / "workspace.txt";
    if (!fs::is_directory(fs::symlink_status(state)) || !bounded(config)) return false;
    std::ifstream input(config);
    std::string line;
    if (!std::getline(input, line) || input.peek() != EOF || line.empty() ||
        line.size() > 2048 || !literal(line)) return false;
    const auto root = fs::path(line);
    if (!root.is_absolute() || root == root.root_path() || !fs::is_directory(fs::symlink_status(root)) ||
        fs::canonical(root) != root) return false;
    for (auto p = fs::canonical(state); ; p = p.parent_path()) {
        if (fs::equivalent(root, p)) return false;
        if (p == p.root_path()) break;
    }
    req.op = routeName(route);
    req.args["root"] = root.string();
    if (route == Route::Read) {
        auto path = prompt.substr(sizeof("read file ")-1);
        if (path.empty() || path.size()>240 || path.find_first_of(":\\\r\n\t") != path.npos ||
            path.front()=='/' || path.front()=='.' || path.find("/.") != path.npos) return false;
        req.args["path"] = path;
        req.args["start"] = "1";
        req.args["end"] = "20";
    }
    if (route == Route::Lookup) {
        auto query = prompt.substr(sizeof("find symbol ")-1);
        if (query.empty() || query.size()>96 ||
            query.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_:") != query.npos)
            return false;
        req.args["query"] = query;
    }
    if (req.id == ext::kGitWorkspace) {
        // Only plain local repositories. No linked worktrees, includes or configured commands.
        auto git = root / ".git";
        if (!fs::is_directory(fs::symlink_status(git)) || !bounded(git/"config") ||
            fs::exists(git/"commondir") || fs::exists(git/"objects/info/alternates")) return false;
        std::ifstream cfg(git/"config");
        std::string section;
        while (std::getline(cfg,line)) {
            std::istringstream fields(fold(line));
            std::string key, eq, value, extra;
            if (!(fields >> key)) continue;
            if (key == "[core]" && !(fields >> extra)) {
                section = "core";
                continue;
            }
            if (key == "[remote" || key == "[branch") {
                if (!(fields >> value) || fields >> extra || value.size() < 4 ||
                    value.front() != '"' || value.substr(value.size()-2) != "\"]" ||
                    value.substr(1,value.size()-3).find_first_not_of(
                        "abcdefghijklmnopqrstuvwxyz0123456789_./-") != value.npos) return false;
                section = key;
                continue;
            }
            if ((section == "[remote" && (key == "url" || key == "fetch")) ||
                (section == "[branch" && (key == "remote" || key == "merge"))) {
                if (!(fields >> eq >> value) || fields >> extra || eq != "=" ||
                    value.find_first_of("\\\"") != value.npos) return false;
                continue;
            }
            if (section != "core") return false;
            static const std::set<std::string> keys{"repositoryformatversion","filemode","bare",
                "logallrefupdates","ignorecase","symlinks","precomposeunicode"};
            if (!keys.count(key) || !(fields >> eq >> value) || eq != "=" ||
                (value != "true" && value != "false" && value != "0") || fields >> extra) return false;
        }
        if (!cfg.eof()) return false;
    }
    return true;
}
}
const char *routeName(Route route) {
    switch (route) {
    case Route::Chat: return "chat";
    case Route::List: return "list";
    case Route::Search: return "search";
    case Route::Research: return "research";
    case Route::Inspect: return "inspect";
    case Route::Overview: return "overview";
    case Route::Lookup: return "lookup";
    case Route::Read: return "read";
    case Route::Status: return "status";
    case Route::Log: return "log";
    case Route::Summary: return "summary";
    case Route::Failures: return "failures";
    }
    return "invalid";
}
Route plan(unsigned mask, const std::string &prompt) {
    if (!mask) return Route::Chat;
    auto s = fold(prompt);
    if (s == "inspect project" || s == "show project overview") return Route::Overview;
    if (s.rfind("find symbol ", 0) == 0) return Route::Lookup;
    if (s.rfind("read file ", 0) == 0) return Route::Read;
    if (s == "show git status" || s == "git status") return Route::Status;
    if (s == "show recent commits" || s == "git log") return Route::Log;
    if (s == "show build summary") return Route::Summary;
    if (s == "show test failures") return Route::Failures;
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
    const bool workspace = !web && route != Route::List && route != Route::Search;
    if (!workspace && !(turn.permissions & (web ? 2 : 1))) return deny("disabled");
    ext::ExtensionRequest req;
    req.state_dir = turn.extensionDir;

    req.id = web ? ext::kOnlineResearch : ext::kLocalNotes;
    if (workspace && !workspaceRequest(req, route, prompt, turn.permissions)) return deny("workspace");
    if (!validState(req.state_dir, req.id)) return deny("invalid_state");
    ext::ExtensionRecord record;
    if (!ext::inspect_extension(req.state_dir, req.id, record)) return deny("unavailable");
    if (!record.enabled) return deny("disabled");
    if (!record.available) return deny("unavailable");
    if (web) {
        req.op = "ask";
        req.args = {{"question", prompt}, {"online", "1"}, {"deadline_ms", "12000"}};
    } else if (!workspace) {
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
    auto response = ext::invoke_extension(req);
    if (workspace && response.payload.size() > 640) {
        if (response.payload.size() > 65536 || !literal(response.payload)) return {};
        response.payload.resize(620);
        while (!response.payload.empty() && !literal(response.payload) && response.payload.size()>616)
            response.payload.pop_back();
        response.payload += "\n[excerpt clipped]";
    }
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

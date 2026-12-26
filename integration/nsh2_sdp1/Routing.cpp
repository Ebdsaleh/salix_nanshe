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
    if (cancel.load() || (web ? (turn.permissions & 6) != 6 : !(turn.permissions & 1))) return {};
    ext::ExtensionRequest req;
    req.state_dir = turn.extensionDir;
    if (!validState(req.state_dir)) return {};
    req.id = web ? ext::kOnlineResearch : ext::kLocalNotes;
    ext::ExtensionRecord record;
    if (!ext::inspect_extension(req.state_dir, req.id, record) || !record.enabled || !record.available)
        return {};
    if (web) {
        req.op = "ask";
        req.args = {{"question", prompt}, {"online", "1"}};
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
    const auto response = ext::invoke_extension(req);
    if (cancel.load() || !response.ok || response.status != "ok" || response.exit_code ||
        response.contract != ext::kContract || response.id != req.id || response.payload.empty() ||
        response.payload.size() > 768 || !literal(response.payload)) return {};
    return "[" + req.id + "/" + req.op + "]\n" + response.payload;
} catch (const std::exception &) { return {}; }

#ifdef CORE_ROUTE_FIXTURE
void researchFixture() {
    ext::ExtensionRecord descriptor{ext::kOnlineResearch, "Scripted research", "Offline test only",
                                    true, false, "available"};
    require(ext::register_extension(descriptor, [] { return true; }, [](const auto &req) {
        ext::ExtensionResponse r;
        r.id = req.id;
        if (req.op == "ask" && req.args.at("online") == "1" && !req.args.at("question").empty()) {
            r.ok = true;
            r.status = "ok";
            r.exit_code = 0;
            r.payload = "Scripted bulletin: 42 [1]\n[1] https://example.invalid/bulletin";
        }
        return r;
    }));
}
#endif
} // namespace interop

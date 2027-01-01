#ifdef PACKET_NET
#include <extensions/online_research/Registration.h>
#include "ResearchPages.h"
#include <research/Investigation.h>
#ifdef CORE_ROUTE_FIXTURE
#include "OnlineResearchFixtureRunner.h"
#endif
#endif
#include "Turn.h"
#include <chrono>
#include <algorithm>
#include <extensions/ExtensionApi.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <set>

namespace interop {
namespace {
using Clock = std::chrono::steady_clock;
thread_local const std::atomic<bool> *activeStop = nullptr;
thread_local Clock::time_point expiry;
struct StopScope {
    explicit StopScope(const std::atomic<bool> &stop) {
        expiry = Clock::now() + std::chrono::seconds(15);
        activeStop = &stop;
    }
    ~StopScope() { activeStop = nullptr; }
};
}
bool gitStop() { return activeStop && (activeStop->load() || Clock::now() >= expiry); }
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
void describeExtensions(const std::string &state) {
#ifdef PACKET_NET
    Turn probe;
    registerResearch(probe);
#endif
    for (const auto &item : ext::list_extensions(state)) {
        bool enabled = item.enabled && validState(state, item.id);
        std::cout << item.id << ' ' << item.available << ' ' << enabled << '\n';
    }
}
const char *routeName(Route route) {
    switch (route) {
    case Route::Review: return "review";
    case Route::Detailed: return "detailed";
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
static bool comparison(const std::string &question) {
#ifdef PACKET_NET
    return nanshe::research::plan_investigation(question).subjects.size()==2;
#else
    // No investigation library in this build. Recognise requests for refusal only.
    const auto s=fold(question);
    return s.find(" vs ")!=s.npos || s.find(" versus ")!=s.npos ||
        s.find(" compared to ")!=s.npos || s.rfind("compare ",0)==0 ||
        s.rfind("differences between ",0)==0 || s.rfind("pros and cons of ",0)==0 ||
        (s.rfind("how do ",0)==0 && s.find(" differ")!=s.npos);
#endif
}
Route plan(unsigned mask, const std::string &prompt) {
    if (!mask) return Route::Chat;
    auto s = fold(prompt);
    if (s == "review latest commit" ||
        (s.rfind("inspect the latest local commit", 0) == 0 &&
         s.find("function") != s.npos && s.find("test") != s.npos)) return Route::Review;
    if (s.rfind("research in detail: ", 0) == 0 ||
        (s.rfind("compare ", 0) == 0 && (s.find("latest ") != s.npos ||
         (s.find(" and ") < s.find(" in ") && s.find(" in ") != s.npos &&
          s.find(',',s.find(" in ")) != s.npos) ||
         s.find("current ") != s.npos || s.find("api differences") != s.npos))) return Route::Detailed;
    if (s == "inspect project" || s == "show project overview") return Route::Overview;
    if (s.rfind("find symbol ", 0) == 0) return Route::Lookup;
    if (s.rfind("read file ", 0) == 0) return Route::Read;
    if (s == "show git status" || s == "git status") return Route::Status;
    if (s == "show recent commits" || s == "git log") return Route::Log;
    if (s == "show build summary") return Route::Summary;
    if (s == "show test failures") return Route::Failures;
    if (s == "list my notes") return Route::List;
    if (s.rfind("search my notes for ", 0) == 0) return Route::Search;
    if (comparison(prompt)) return Route::Detailed;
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
    StopScope scope(cancel);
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
        req.args = {{"question", prompt}, {"online", "1"},{"session",turn.researchSession}, {"deadline_ms", "12000"}};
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


namespace {
bool permitted(const ext::ExtensionRequest &req) {
    ext::ExtensionRecord record;
    return validState(req.state_dir, req.id) && ext::inspect_extension(req.state_dir, req.id, record) &&
           record.enabled && record.available;
}

// Only identifiers from added signature-like lines can become lookup arguments.
// Neither paths nor arbitrary diff lines can become commands.
using Candidate=std::pair<std::string,std::string>;
std::vector<Candidate> changedSymbols(const std::string &patch) {
    std::vector<Candidate> found;
    std::istringstream lines(patch);
    std::string line, path;
    while (std::getline(lines,line)) {
        if (line.rfind("DIFF diff --git ",0)==0) path.clear();
        if (line.rfind("DIFF +++ b/",0)==0) {
            path=line.substr(11);
            if (path.empty() || path.size()>120 || path.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-")!=path.npos ||
                path.find("..")!=path.npos) path.clear();
            continue;
        }
        if (path.empty() || line.rfind("DIFF +",0)!=0) continue;
        const auto open=line.find('(',6);
        if (open==line.npos || open<=6) continue;
        const auto start=line.find_last_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_",open-1);
        if (start==line.npos || start<6 || open<=start+1 || open-start>97) continue;
        auto id=line.substr(start+1,open-start-1);
        if (id=="if" || id=="for" || id=="while" || id=="switch" || id=="catch" ||
            id=="return" || id=="sizeof" || line.find(')',open)==line.npos) continue;
        Candidate item{path,id};
        if (std::find(found.begin(),found.end(),item)==found.end()) found.push_back(item);
        if (found.size()==3) break;
    }
    return found;
}
std::string excerpt(const std::string &s, std::size_t cap) {
    if (s.size()<=cap) return s;
    auto out=s.substr(0,cap-12);
    while (!out.empty() && !literal(out)) out.pop_back();
    return out+" [clipped]";
}
}

Workflow executeWorkflow(const Turn &turn, Route route, const std::string &prompt,
                         const std::atomic<bool> &cancel) try {
    StopScope scope(cancel);
    if (prompt.size()>200 || gitStop()) return {};
    auto run = [&](const char *name, const ext::ExtensionRequest &req, std::size_t cap,
                   bool skip=false) {
        auto started=Clock::now();
        turn.report(name);
        ext::ExtensionResponse r;
        if (!skip && !gitStop() && permitted(req)) r=ext::invoke_extension(req);
        const bool late=gitStop();
        bool valid=!skip && !late && r.ok && r.status=="ok" && !r.exit_code &&
            r.contract==ext::kContract && r.id==req.id && !r.payload.empty() &&
            r.payload.size()<=cap && literal(r.payload);
        auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-started).count();
        std::string result=cancel.load() ? "cancelled" : valid ? "completed" :
            skip ? "refused skipped" : late || r.payload.size()>cap ? "refused budget" :
            r.status=="held" ? "refused missing" : "refused unavailable";
        turn.report("result "+std::to_string(valid ? r.payload.size() : 0)+" "+
                    std::to_string(ms)+" "+result);
        if (!valid) r.payload.clear();
        return r;
    };
    ext::ExtensionRequest req;
    req.state_dir=turn.extensionDir;
    if (route==Route::Detailed) {
#ifdef PACKET_NET
        if ((turn.permissions & 6)!=6) return {};
        req.id=ext::kOnlineResearch;
        req.op="ask";
        const auto question=fold(prompt).rfind("research in detail: ",0)==0 ? prompt.substr(20) : prompt;
        if (question.empty()) return {};
        req.args={{"question",question},{"online","1"},{"session",turn.researchSession},{"deadline_ms","12000"},
                  {"mode","auto"},{"text_bytes","690"},{"prompt_bytes","1024"}};
        const nanshe::online_research_extension::ScopedStopCheck stop([] {return gitStop();});
        auto shortResult=run("research",req,768);
        if (shortResult.payload.empty() || gitStop()) {
            if (turn.researchStatus) turn.researchStatus(cancel.load() ? "cancelled" :
                shortResult.status=="held" ? "no_evidence" : "error");
            return {};
        }
        const std::string label="cited excerpts; detail_ref=";
        if (shortResult.detail.rfind(label,0)!=0) return {};
        auto ref=shortResult.detail.substr(label.size());
        if (ref.empty() || ref.size()>64 || ref.find_first_not_of(
            "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_.-")!=ref.npos) return {};
        req.op="detail";
        const bool coverage=comparison(question);
        req.args={{"ref",ref},{"view","records"},{"max_bytes","8192"},{"session",turn.researchSession}};
#ifdef CORE_ROUTE_FIXTURE
        // A guessed reference in the same state directory must fail under another session.
        auto other=req;
        other.args["session"]="different-session";
        auto denied=ext::invoke_extension(other);
        if (denied.ok || denied.status!="held" || denied.payload.find("unknown-ref")==std::string::npos)
            return {};
#endif
        unsigned budget=ResearchPages::pageLimit;
        auto readView=[&](ResearchPages &pages) {
            while (budget && !gitStop()) {
                --budget;
                req.args["cursor"]=std::to_string(pages.cursor);
                req.args["offset"]=std::to_string(pages.offset);
                auto page=run("detail",req,ResearchPages::pageBytes);
                if (page.payload.empty()) return false;
                pages.consume(page.payload,ref);
                if (pages.complete()) return true;
            }
            return false;
        };
        ResearchPages pages;
        std::string detail, signals;
        try {
            if (readView(pages)) {
                detail=pages.render(shortResult.payload);
                signals=pages.guidance();
                if (coverage) {
                    ResearchPages aspects;
                    req.args["view"]="coverage";
                    if (readView(aspects)) {
                        pages.associate(aspects);
                        detail=pages.render(shortResult.payload);
                    }
                }
            }
        } catch (const std::exception &) {
            // Retain validated ordinary detail if the optional projection fails.
        }
        if (gitStop()) return {};
        turn.researchStatus("cited");
        if (detail.empty()) signals="Partial detail. ";
        if (signals.size()+shortResult.payload.size()+prompt.size()+64>maxPrompt) signals.clear();
        return {"[online_research/ask]\n"+signals+shortResult.payload,
                detail.empty() ? "\n[partial: detail unavailable, inconsistent or over budget]" :
                "\n[online_research/detail untrusted]\n"+detail};
#else
        return {};
#endif
    }
    if (route!=Route::Review) return {};
    auto lookup=req, summary=req;
    if (!workspaceRequest(req,Route::Status,"",turn.permissions) ||
        !workspaceRequest(lookup,Route::Overview,"",turn.permissions) ||
        !workspaceRequest(summary,Route::Summary,"",turn.permissions) ||
        req.args.at("root")!=lookup.args.at("root") || req.args.at("root")!=summary.args.at("root") ||
        !permitted(req) || !permitted(lookup) || !permitted(summary)) return {};
    req.op="show";
    req.args["rev"]="HEAD";
    auto patch=run("show",req,8192).payload;
    if (gitStop() || patch.rfind("INSPECT rev=",0)!=0) return {};
    const auto rev=patch.substr(12,patch.find('\n')-12);
    if ((rev.size()!=40 && rev.size()!=64) || rev.find_first_not_of("0123456789abcdef")!=rev.npos) return {};
    const auto candidates=changedSymbols(patch);
    std::string body="[git_workspace/show] "+rev+"\n[project_context/lookup] working-tree candidates, not semantic proof\n";
    lookup.op="lookup";
    if (candidates.empty()) {
        run("lookup",lookup,16384,true);
        body+="[partial: no added signature identified]\n";
    }
    for (const auto &candidate: candidates) {
        lookup.args["query"]=candidate.second;
        const auto matches=run("lookup",lookup,16384).payload;
        if (gitStop()) return {};
        const auto at=matches.find("EXCERPT path="+candidate.first+" line=");
        if (at==matches.npos) body+="[partial: no matching path]\n";
        else {
            const auto row=matches.substr(at,matches.find('\n',at)-at);
            body+=excerpt(candidate.second+" "+row,90)+"\n";
        }
    }
    auto tests=run("summary",summary,16384).payload;
    if (gitStop()) return {};
    const auto counts=tests.find("COUNTS ");
    body+="[build_evidence/summary] local reports, commit binding unverified\n";
    if (counts==tests.npos) body+="[partial: test results unavailable]";
    else {
        // Keep the actual totals even when the registry enumerates many reports first.
        const auto end=tests.find('\n',counts);
        const auto totals=tests.substr(counts,end-counts);
        body+=excerpt(tests.substr(0,counts),130)+"\n"+excerpt(totals,110);
        const auto failed=totals.find(" failed=");
        if (failed!=totals.npos && failed+8<totals.size() &&
            totals[failed+8]>='1' && totals[failed+8]<='9') {
            summary.op="failures";
            const auto errors=run("failures",summary,16384).payload;
            if (gitStop()) return {};
            const auto line=errors.find("FAIL ");
            body+="\n[build_evidence/failures] ";
            body+=line==errors.npos ? "partial: unavailable" : excerpt(
                errors.substr(line,errors.find('\n',line)-line),120);
        }
    }
    std::string note;
    if (turn.permissions & 512) {
        // Reserve the typed request without enabling a feature-branch implementation.
        ext::ExtensionRequest integrity;
        integrity.id="evidence_integrity";
        integrity.state_dir=turn.extensionDir;
        integrity.op="summary";
        integrity.args["root"]=req.args.at("root");
        turn.report("integrity");
        turn.report("result 0 0 refused unavailable");
        note="\n["+integrity.id+"/"+integrity.op+"] HELD: checksum not verified";
    }
    if (body.size()+note.size()+prompt.size()+32 > maxPrompt) {
        // Prefer preserving the counts over an optional long diagnostic.
        const auto extra=body.find("\n[build_evidence/failures]");
        if (extra!=body.npos) body.resize(extra);
        body+="\n[excerpt clipped]";
    }
    if (body.size()+note.size()+prompt.size()+32 <= maxPrompt) return {body+note,{}};
    return {body,note};
} catch (const std::exception &) { return {}; }

#ifdef PACKET_NET
void registerResearch(Turn &turn) {
    namespace online = nanshe::online_research_extension;
#ifdef CORE_ROUTE_FIXTURE
    online::Runner runner = [](const auto &request, const auto &cancelled, const auto &progress) {
        auto response = nanshe::research_test::fixture_run(request, cancelled, progress);
        // Exercise the real record pager with long synthetic passages. No additional claims.
        if (response.evidence && response.evidence->synthetic && request.question.rfind("Compare SDL2",0)==0 && request.question.find(" in ")==std::string::npos) {
            auto expanded=std::make_shared<online::Evidence>(*response.evidence);
            for (unsigned i=0;i<2;++i) {
                nanshe::research::Citation extra;
                extra.number=static_cast<unsigned>(expanded->sources.size()+1);
                extra.title="Synthetic pagination boundary";
                extra.url="https://fixture.invalid/page-"+std::to_string(i);
                extra.passage=std::string(4060,i ? 'x' : '"');
                extra.digest_hex=nanshe::research::hex_digest(dp::sha256(
                    reinterpret_cast<const std::uint8_t*>(extra.passage.data()),extra.passage.size()));
                expanded->sources.push_back(extra);
            }
            response.evidence=expanded;
        }
        return response;
    };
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

#include <extensions/online_research/Registration.h>
#include <chrono>
#include <csignal>
#include <deque>
#include <iostream>
#include <future>
#include <mutex>
#include <sstream>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
namespace nanshe::online_research_extension {
namespace {
thread_local std::function<bool()> t_stop_check;
thread_local std::string t_caller;                  // host-authenticated identity
thread_local unsigned long long t_scope = 0;        // innermost ScopedStopCheck, else 0
std::atomic<unsigned long long> g_scopes{0};

std::string sized(const std::string& s) { return std::to_string(s.size()) + ":" + s; }
// The host scope in force now; empty when there is none.
std::string owner_now() {
    if (!t_caller.empty()) return "C" + sized(t_caller);
    if (t_scope) return "T" + std::to_string(t_scope);
    return {};
}

// The runner blocks on the network, so it gets its own thread; the caller's thread watches
// the deadline, the registration flag and its own per-turn check.
Response run(const Request& request, const Runner& runner, const std::atomic<bool>* external,
             const research::ProgressFn& progress) {
    const auto stop = [&]() { return (external && external->load()) || (t_stop_check && t_stop_check()); };
    std::atomic<bool> cancelled{stop()};
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(request.deadline_ms);
    auto work = std::async(std::launch::async, [&]() { return runner(request, cancelled, progress); });
    while (work.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready) {
        if (!cancelled.load() && (std::chrono::steady_clock::now() >= end || stop())) cancelled.store(true);
    }
    return work.get();
}

extensions::ExtensionResponse to_extension(const Response& r, const std::string& status, const std::string& detail) {
    extensions::ExtensionResponse out;
    out.id = kId;
    out.ok = r.exit_code == 0;
    out.status = status;
    out.detail = detail;
    out.payload = r.json;
    out.exit_code = r.exit_code;
    return out;
}

std::atomic<bool> g_signalled{false};
#if defined(_WIN32)
BOOL WINAPI on_console_event(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) { g_signalled.store(true); return TRUE; }
    return FALSE;
}
#else
extern "C" void nanshe_online_research_on_signal(int) { g_signalled.store(true); }
#endif
int emit(const Response& r) {
    std::cout << r.json << std::endl;
    return r.exit_code;
}
} // namespace

ScopedStopCheck::ScopedStopCheck(std::function<bool()> check) : previous_(std::move(t_stop_check)) {
    t_stop_check = std::move(check);
    previous_scope_ = t_scope;
    scope_ = t_scope = ++g_scopes;
}
ScopedStopCheck::~ScopedStopCheck() {
    t_stop_check = std::move(previous_);
    t_scope = previous_scope_;
    drop_evidence("T" + std::to_string(scope_));
}
ScopedCaller::ScopedCaller(std::string host_identity) : previous_(std::move(t_caller)) {
    t_caller = host_identity.size() <= 128 ? std::move(host_identity) : std::string();
}
ScopedCaller::~ScopedCaller() { t_caller = std::move(previous_); }
void end_caller(const std::string& host_identity) { drop_evidence("C" + sized(host_identity)); }

bool parse_typed(const extensions::ExtensionRequest& in, Request& out, std::string& why) {
    std::vector<std::string> args{in.op == "ask" ? std::string("research") : in.op};
    std::string stdin_text;
    for (const auto& [key, value] : in.args) {
        if (key == "question") { args.push_back("--query"); args.push_back(value); }
        else if (key == "online") {
            if (value == "1") args.push_back("--allow-online");
            else if (value != "0") { why = "online is 0 or 1"; return false; }
        }
        else if (key == "provider" || key == "lang" || key == "sources" || key == "mode" || key == "ref" || key == "session" ||
                 key == "id" || key == "cursor" || key == "offset" || key == "view") { args.push_back("--" + key); args.push_back(value); }
        else if (key == "page") { if (value.size() > 64) { why = "page token too long"; return false; } }
        else if (key == "max_bytes") { args.push_back("--max-bytes"); args.push_back(value); }
        else if (key == "text_bytes") { args.push_back("--text-bytes"); args.push_back(value); }
        else if (key == "prompt_bytes") { args.push_back("--prompt-bytes"); args.push_back(value); }
        else if (key == "deadline_ms") { args.push_back("--deadline-ms"); args.push_back(value); }
        else if (key == "answer") { args.push_back("--answer-stdin"); stdin_text = value; }
        else if (key == "format") {
            if (value != "text" && value != "json") { why = "format is text or json"; return false; }
        }
        else if (key != "workspace") { why = "unknown argument: " + key.substr(0, 32); return false; }
    }
    std::istringstream stream(stdin_text);
    return parse_request(args, stream, out, why);
}

bool register_online_research(Runner runner, const std::atomic<bool>* cancel, research::ProgressFn progress) {
    if (!runner) return false;
    extensions::ExtensionRecord descriptor;
    descriptor.id = kId;
    descriptor.name = kName;
    descriptor.description = kDescription;
    return extensions::register_extension(
        descriptor, [] { return true; },     // registered = usable; online is decided per call
        [runner, cancel, progress](const extensions::ExtensionRequest& request) {
            Request typed;
            std::string why;
            if (!parse_typed(request, typed, why)) return to_extension(invalid_request(why), "error", why);
            const std::string owner = owner_now();
            const std::string scope = sized(request.state_dir) + owner + "|" + typed.session;
            if (typed.op == Operation::Detail) {
                const auto format = request.args.find("format");
                typed.detail.text = format != request.args.end() && format->second == "text";
                const auto stop = [cancel]() { return (cancel && cancel->load()) || (t_stop_check && t_stop_check()); };
                auto reply = [](const DetailResult& d) {
                    auto out = to_extension({d.ok ? 0 : 2, {}, {}, {}}, d.ok ? "ok" : "held", "research detail: " + d.state);
                    out.payload = d.payload;
                    return out;
                };
                if (owner.empty()) return reply(detail_refusal("no-caller", typed.ref, typed.detail.text));
                StoredResult stored;
                const Lookup found = find_evidence(scope, typed.ref, stored);
                if (found != Lookup::Found)
                    return reply(detail_refusal(found == Lookup::Expired ? "expired" : "unknown-ref", typed.ref, typed.detail.text));
                if (stop()) return reply(detail_refusal("cancelled-retrieval", typed.ref, typed.detail.text));
                const auto page = request.args.find("page");
                if (page != request.args.end()) {
                    if (request.args.count("cursor") || request.args.count("offset") || request.args.count("id"))
                        return reply(detail_refusal("invalid-request", typed.ref, typed.detail.text));
                    if (!open_page_token(page->second, typed.detail.coverage ? scope + "\ncoverage" : scope, typed.ref, typed.detail.cursor, typed.detail.offset))
                        return reply(detail_refusal("invalid-page", typed.ref, typed.detail.text));
                }
                typed.detail.scope = scope;
                // A bare `detail ref=N` returns the whole stored result, as it did before; any
                // slicing argument (or view=records) selects nanshe.research-detail/1.
                bool records = false;
                for (const char* key : {"cursor", "offset", "id", "max_bytes", "format", "page"}) records = records || request.args.count(key);
                const auto view = request.args.find("view");
                if (view != request.args.end()) records = view->second == "records" || view->second == "coverage";
                if (!records) {
                    const char* kept = stored.exit_code == 0 ? "ok" : (stored.exit_code == 2 ? "held" : "error");
                    return to_extension({stored.exit_code, stored.json, {}, {}}, kept, "stored result");
                }
                return reply(render_detail(stored.evidence ? *stored.evidence : Evidence{}, typed.ref, typed.detail,
                                           stored.expires_in_ms, stop));
            }
            const Response r = run(typed, runner, cancel, progress);
            const char* status = r.exit_code == 0 ? "ok" : (r.exit_code == 2 ? "held" : "error");
            auto out = to_extension(r, status, "see payload.outcome");
            const auto format = request.args.find("format");
            if (typed.op == Operation::Research && (format == request.args.end() || format->second == "text")) {
                out.payload = r.text;
                const std::string ref = "detail_ref=" + (owner.empty() ? unused_ref()
                                        : keep_evidence(scope, {r.evidence, r.json, r.exit_code, 0, owner}));
                out.detail = (r.exit_code == 0 ? "cited excerpts; " : "no evidence; ") + ref;
                if (r.exit_code == 0 && r.text.empty()) {   // nothing fits beside this question
                    out.ok = false;
                    out.status = "held";
                    out.exit_code = 2;
                    out.detail = "evidence does not fit the text budget; " + ref;
                }
            }
            return out;
        });
}

int run_process(int argc, char** argv, Runner runner) {
#if defined(_WIN32)
    SetConsoleCtrlHandler(on_console_event, TRUE);
#else
    std::signal(SIGINT, nanshe_online_research_on_signal);
    std::signal(SIGTERM, nanshe_online_research_on_signal);
    std::signal(SIGPIPE, SIG_IGN);
#endif
    if (argc < 4 || std::string(argv[1]) != "--state" || !*argv[2])
        return emit(invalid_request("usage: --state DIR -- enable|disable|describe|route|research|check|detail"));
    const std::string state = argv[2];
    std::vector<std::string> args(argv + 3, argv + argc);
    if (!args.empty() && args[0] == "--") args.erase(args.begin());
    if (args.size() == 1 && (args[0] == "enable" || args[0] == "disable")) {
        const auto changed = extensions::set_extension_enabled(state, kId, args[0] == "enable");
        return emit(registry_result(changed.exit_code, changed.status, changed.detail));
    }
    Request request;
    std::string why;
    if (!parse_request(args, std::cin, request, why)) return emit(invalid_request(why));
    register_online_research(runner, &g_signalled, [](const std::string& line) {
        std::cerr << "[online_research] " << line << std::endl;
    });
    // Go through the registry so the operator's enable switch applies to this process too.
    extensions::ExtensionRequest typed;
    typed.id = kId;
    typed.op = request.op == Operation::Research ? "ask" : request.op == Operation::Route ? "route"
             : request.op == Operation::Check ? "check" : request.op == Operation::Detail ? "detail" : "describe";
    if (request.op == Operation::Detail) typed.args["ref"] = request.ref;
    typed.state_dir = state;
    typed.args["format"] = "json";
    if (!request.question.empty()) typed.args["question"] = request.question;
    if (request.op == Operation::Research) {
        typed.args["online"] = request.allow_online ? "1" : "0";
        typed.args["provider"] = request.provider;
        typed.args["lang"] = request.lang;
        typed.args["prompt_bytes"] = std::to_string(request.prompt_bytes);
        typed.args["deadline_ms"] = std::to_string(request.deadline_ms);
        typed.args["mode"] = request.mode == Mode::Single ? "single" : request.mode == Mode::Multi ? "multi" : "auto";
        if (request.text_bytes) typed.args["text_bytes"] = std::to_string(request.text_bytes);
    }
    if (request.op == Operation::Check) {
        typed.args["answer"] = request.answer;
        std::string list;
        for (const unsigned n : request.allowed) list += (list.empty() ? "" : ",") + std::to_string(n);
        typed.args["sources"] = list;
    }
    const auto response = extensions::invoke_extension(typed);
    if (!response.payload.empty()) return emit({response.exit_code, response.payload});
    return emit(registry_result(response.exit_code, response.status, response.detail));
}
} // namespace nanshe::online_research_extension

#include <extensions/online_research/Registration.h>
#include <chrono>
#include <csignal>
#include <iostream>
#include <future>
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
}
ScopedStopCheck::~ScopedStopCheck() { t_stop_check = std::move(previous_); }

bool parse_typed(const extensions::ExtensionRequest& in, Request& out, std::string& why) {
    std::vector<std::string> args{in.op == "ask" ? std::string("research") : in.op};
    std::string stdin_text;
    for (const auto& [key, value] : in.args) {
        if (key == "question") { args.push_back("--query"); args.push_back(value); }
        else if (key == "online") {
            if (value == "1") args.push_back("--allow-online");
            else if (value != "0") { why = "online is 0 or 1"; return false; }
        }
        else if (key == "provider" || key == "lang" || key == "sources") { args.push_back("--" + key); args.push_back(value); }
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
            const Response r = run(typed, runner, cancel, progress);
            const char* status = r.exit_code == 0 ? "ok" : (r.exit_code == 2 ? "held" : "error");
            auto out = to_extension(r, status, "see payload.outcome");
            const auto format = request.args.find("format");
            if (typed.op == Operation::Research && (format == request.args.end() || format->second == "text")) {
                out.payload = r.text;
                out.detail = r.exit_code == 0 ? "cited excerpts" : "no evidence; ask with format=json for the reason";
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
        return emit(invalid_request("usage: --state DIR -- enable|disable|describe|route|research|check"));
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
             : request.op == Operation::Check ? "check" : "describe";
    typed.state_dir = state;
    typed.args["format"] = "json";
    if (!request.question.empty()) typed.args["question"] = request.question;
    if (request.op == Operation::Research) {
        typed.args["online"] = request.allow_online ? "1" : "0";
        typed.args["provider"] = request.provider;
        typed.args["lang"] = request.lang;
        typed.args["prompt_bytes"] = std::to_string(request.prompt_bytes);
        typed.args["deadline_ms"] = std::to_string(request.deadline_ms);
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

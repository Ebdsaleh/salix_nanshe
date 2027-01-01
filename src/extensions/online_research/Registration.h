#pragma once
// Plugs the research controller into Grok's nanshe.extensions/1 registry through its public
// register_extension() seam; the registry itself is unchanged. The registry keeps the
// operator's enable switch (online_research defaults to DISABLED) and refuses when off.
//
//   register_online_research(live_runner());          // once, before serving requests
//   set_extension_enabled(state, "online_research", true);
//   ExtensionRequest r; r.id = "online_research"; r.op = "ask"; r.state_dir = state;
//   r.args = {{"question", text}, {"online", "1"}};
//   ExtensionResponse out = invoke_extension(r);      // out.payload = JSON
//
// ops: ask (question, online 0|1 default 0, provider, lang, prompt_bytes, deadline_ms),
// route (question), check (answer, sources "1,2"), describe. `workspace` is ignored.
// format=text (default): for ask, payload is at most 768 bytes of excerpts and URLs.
// format=json: payload is the full JSON result. Other ops always return JSON.
// invoke_extension blocks. Stop is the `cancel` flag given at registration (set from any
// thread), or a ScopedStopCheck, which is polled on the calling thread every 20 ms. The
// runner (and `progress`) executes on a second thread while the caller waits.
// The registry is not thread safe: register, enable and invoke from one thread.
#include <extensions/ExtensionApi.h>
#include <extensions/online_research/OnlineResearch.h>
#include <functional>
namespace nanshe::online_research_extension {
// Runs one parsed `research` request over some DataPacket lane (live or fixture).
using Runner = std::function<Response(const Request&, const std::atomic<bool>& cancelled,
                                      const research::ProgressFn&)>;
// Who may retrieve evidence. Every reference is bound to state_dir, the optional `session`
// label, and ONE of these host-created scopes (request arguments cannot set either):
//  1. ScopedCaller: an identity the HOST has authenticated (for example one resident client
//     connection). Evidence outlives the turn and is visible to that identity only.
//  2. Otherwise the innermost ScopedStopCheck: evidence is visible only to calls made inside
//     that same scope on that thread, and is dropped when the scope ends.
//  3. Neither: nothing is kept; `detail` answers "no-caller".
// A `session` string is a label inside a scope, never a credential on its own.
class ScopedCaller {
public:
    explicit ScopedCaller(std::string host_identity);   // empty or over 128 bytes: no identity
    ~ScopedCaller();
    ScopedCaller(const ScopedCaller&) = delete;
    ScopedCaller& operator=(const ScopedCaller&) = delete;
private:
    std::string previous_;
};
// Drops everything kept for an identity, e.g. when its connection closes.
void end_caller(const std::string& host_identity);
// Per-turn Stop for the current thread, e.g.
//   ScopedStopCheck stop([&] { return cancel.load() || poll_controls(); });
class ScopedStopCheck {
public:
    explicit ScopedStopCheck(std::function<bool()> check);
    ~ScopedStopCheck();
    ScopedStopCheck(const ScopedStopCheck&) = delete;
    ScopedStopCheck& operator=(const ScopedStopCheck&) = delete;
private:
    std::function<bool()> previous_;
    unsigned long long previous_scope_ = 0, scope_ = 0;
};
bool register_online_research(Runner runner, const std::atomic<bool>* cancel = nullptr,
                              research::ProgressFn progress = {});
Runner live_runner();                                // LiveRunner.cpp: DNS, TLS, providers
// Typed form of an argument list; false (with why) for unknown keys or values.
bool parse_typed(const extensions::ExtensionRequest& in, Request& out, std::string& why);
// Shared process entry:  --state DIR -- <enable|disable|describe|route|research|check> ...
int run_process(int argc, char** argv, Runner runner);
} // namespace nanshe::online_research_extension

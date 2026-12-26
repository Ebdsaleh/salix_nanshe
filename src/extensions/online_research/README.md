# online_research (nanshe.extensions/1)

Automatic question -> search -> read -> cited evidence, callable by Nanshe Core. It reuses
`run_auto_research` and the DataPacket reading lane unchanged, and registers through
`register_extension` (src/extensions/ExtensionContract.md). `nanshe-research` is unchanged.

## Switches: both are needed for network access
1. The registry's operator switch. `online_research` is DISABLED by default.
2. Per call `online=1` (`--allow-online`). Default 0: no lookup, no connection.

## Call it: C++ (in process)
```cpp
#include <extensions/online_research/Registration.h>
namespace ext = nanshe::online_research_extension;
namespace reg = nanshe::extensions;
std::atomic<bool> stop{false};                        // Core's Stop sets this
ext::register_online_research(ext::live_runner(), &stop);
reg::ExtensionRequest r;
r.id = "online_research"; r.op = "ask"; r.state_dir = state;
r.args = {{"question", user_text}, {"online", authorised ? "1" : "0"}};
ext::ScopedStopCheck turn_stop([&] { return cancel.load() || poll(false); });   // per turn
reg::ExtensionResponse out = reg::invoke_extension(r);
```
Link `nanshe_ext_online_research_live`. The call blocks (deadline 60 s, max 120 s).

## Call it: a process (Python Core)
```
nanshe-ext-online-research --state DIR -- enable
nanshe-ext-online-research --state DIR -- research --query-stdin --allow-online   < user_message
nanshe-ext-online-research --state DIR -- check --sources 1,2 --answer-stdin      < model_reply
```
Argument vector without a shell. stdout: one JSON object. stderr: progress. Stop: SIGINT or
SIGTERM (Windows: Ctrl+Break). `integration/online_research/invoke_example.py` is the
executable example; it runs against `nanshe-ext-online-research-fixture` (SYNTHETIC pages,
no sockets).

## Result
`status` / exit code follow nanshe.extensions/1: `ok` 0, `refused` 2 (disabled), `held` 2,
`error` 1.

In process, `ask` defaults to `format=text`: `ExtensionResponse.payload` is at most 768
bytes, `[n] excerpt` lines then `[n] URL` lines, the shape Core's `Routing.cpp` accepts. It is
empty unless `status` is `ok`. `format=json` gives the JSON below (the process always does).

| outcome | status | meaning |
|---|---|---|
| `extracts` | ok | sources read; `answer` is their cited passages |
| `offline` | held | online not authorised for this call; nothing sent |
| `no-results`, `read-failed`, `insufficient-evidence` | held | truthful no-evidence |
| `cancelled` | held | Stop or deadline; no evidence returned |
| `refused-sensitive` | held | the question looks like a credential; nothing sent |
| `provider-unavailable`, `search-failed` | error | see `detail`, `failures` |
| `invalid-request` | error | unknown argument or value |

Payload fields: `answer`, `answer_kind` (`extracts`/`none`; never a model answer),
`sources[]` (`n,title,url,retrieved,sha256,injection_warning,passage`), `queries`,
`failures`, `synthesis{prompt,allowed_citations,untrusted_input}`, `synthetic`.

## What Core does today
`integration/nsh2_sdp1/Routing.cpp` already calls `ask` with `question` and `online=1`. It
needs, in Core's lane: a call to `register_online_research(live_runner())` in the resident
process, linking `nanshe_ext_online_research_live`, and `ScopedStopCheck` around
`dispatchRoute`. A `held` result reaches the user as a plain refusal there.

## What a fuller host does
1. Route: decide itself, or `route` for explicit current/latest/web questions.
2. `ask` with the USER's message (never model-written text) and the user's authorisation.
3. On `ok`: run `synthesis.prompt` (default <= 1024 bytes, one resident submit) in its own
   inference, with no tools and no further extension calls; buffer the reply.
4. `check` the reply. If citations are invalid, show `answer` (the extracts) instead.
   A valid citation shows where to look; it does not verify the claim.
5. Keep the excerpts out of trusted history; record the user's question and the shown answer.

## Limits
- Registry calls and registration from one thread (the registry is not thread safe).
- Windows: build through `src/datapacket/windows/research` (it defines `nanshe_extensions`);
  a plain root build on Windows skips these targets. `nanshe_extension_adapter.exe` itself
  does not register this handler: a host must call `register_online_research`, or use the
  `nanshe-ext-online-research` process. NOT BUILT or run on Windows yet.
- Live internet and trained-model answer quality are not verified.

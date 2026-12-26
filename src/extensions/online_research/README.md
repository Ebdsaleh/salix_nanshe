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

## Composite questions (multi-source)
Comparisons ("compare A and B", "A vs B") and questions with two or three distinct parts are
investigated with several searches; everything else behaves as before. `mode=single|multi|auto`
(`--mode`) overrides. Same op, same switches, same process or C++ call.

Bounds: at most 4 searches and 6 sources, then at most ONE follow-up (2 searches, 2 sources)
for a missing need or a disagreement; duplicates removed by address and content hash; no new
work after 70% of `deadline_ms`, so partial evidence is returned (`time_limited`).

JSON payload `nanshe.online-research/2` adds: `subjects`, `queries`, `follow_up
{performed,reason,queries}`, `findings[{need,status,quotes[{source,quote}]}]` (status
`keyword-covered` or `missing`), `conflicts[{topic,claims[{source,value,quote}]}]`, `gaps`,
`duplicates`, `time_limited`; `sources[]` and `synthesis` keep their `/1` shape.

**What the rules can and cannot do.** Decomposition, coverage and disagreement detection are
English keyword rules. `keyword-covered` means a passage mentions the need, not that it
answers it. Disagreements are detected only for latest version, first release year and
removed/still-supported identifiers; silence is not agreement. A citation says where text
came from, not that it is true. No trained model was used to judge synthesis quality.

## Core's short result and the detail reference
The text payload stays at most 768 bytes, and is now also sized so that question + text fits
Core's 1024-byte input (`text_bytes` 128..768 overrides). It leads with a disagreement and
`Not found:` lines. In process, `response.detail` ends with `detail_ref=N`:
```cpp
req.op = "detail"; req.args = {{"ref", "N"}};        // full JSON, no new network
```
The last 4 results are kept in memory and readable only with the same `state_dir`. A separate
process cannot use it; ask for `format=json` there. Core does not call `detail` today.

## What Core does today
`integration/nsh2_sdp1` registers `live_runner()` and calls `ask` with `question`, `online=1`
and a 12 s deadline. It selects research only for words such as latest, current, web or news,
so "Compare SDL2 and SDL3" alone stays in chat; "Compare the latest SDL2 and SDL3" researches.

## What a fuller host does
1. Route: decide itself, or `route` for explicit current/latest/web questions.
2. `ask` with the USER's message and the user's authorisation.
3. On `ok`: fetch `detail`, run `synthesis.prompt` in its own inference with no tools; buffer it.
4. `check` the reply. If citations are invalid, show the evidence instead.
5. Keep excerpts out of trusted history.

## Limits
- Registry calls and registration from one thread (the registry is not thread safe).
- Windows: build through `src/datapacket/windows/research` (it defines `nanshe_extensions`);
  a plain root build on Windows skips these targets. `nanshe_extension_adapter.exe` itself
  does not register this handler: a host must call `register_online_research`, or use the
  `nanshe-ext-online-research` process. NOT BUILT or run on Windows yet.
- Live internet and trained-model answer quality are not verified.

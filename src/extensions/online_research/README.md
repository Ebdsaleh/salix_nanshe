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
The text payload stays at most 768 bytes, and is sized so that question + text fits Core's
1024-byte input (`text_bytes` 128..768 overrides). It leads with disagreements and `Not found:`
lines and is a SUMMARY: it is not the complete evidence. For that, use `detail`.

## Who may read evidence (required for `detail`)
`session` is a label chosen by the caller. It is NOT authentication. References and page tokens
are bound to `state_dir`, the label, and one scope that only host C++ code can create:

| Host scope | Visible to | Lasts |
|---|---|---|
| `ScopedCaller("...")`, an identity the host has authenticated | that identity | 10 min; `end_caller` drops it |
| none, but inside a `ScopedStopCheck` | calls inside that same scope and thread | until the scope ends |
| neither | nobody: `detail` answers `no-caller` | not kept |

What this does not do: it cannot verify the identity the host passes in, and it does not separate
two clients that a host serves under one identity or one enclosing scope. It is not a boundary
against code in the same process. A host without an authenticated identity for its clients must
treat cross-client confidentiality as not established.

## Typed interface (`ResearchEvidence.h`, header only)
```cpp
const ext::ScopedCaller caller(client_identity);       // set on the thread that calls
const ext::ResearchCall call{state, session_label};
const auto answer = ext::research_ask(call, question, authorised);
std::string page;                                      // empty: first page
for (int i = 0; i < kMyPageCap && !answer.ref.empty(); ++i) {
    const auto p = ext::research_page(call, answer.ref, page, 8192);
    if (!p.ok) break;                                  // p.state says why
    use(p.payload);
    if (p.complete) break;
    page = p.next_page;
}
```

## Research detail: `nanshe.research-detail/1`
In process only. After an `ask` in the default text format, `response.detail` ends with
`detail_ref=N` (7 digits). No network and no model are used to retrieve.

```cpp
req.op = "detail"; req.args = {{"ref", ref}};                 // whole stored JSON (Core M06)
req.args = {{"ref", ref}, {"view", "records"}};                // first slice
req.args = {{"ref", ref}, {"cursor", "6"}, {"offset", "0"}};  // continue: next_cursor, next_offset
req.args = {{"ref", ref}, {"id", "s-26c94f1235e64433"}};      // one record
```

| Argument | Meaning |
|---|---|
| `ref` | required |
| `session` | optional label (1..64 of `A-Z a-z 0-9 . _ -`); give the SAME value to `ask` and `detail` |
| `page` | the previous reply's `next_page`; not combinable with `cursor`, `offset` or `id` |
| `cursor`, `offset` | record index, and byte offset into that record's excerpt |
| `id` | one record by evidence id |
| `max_bytes` | bound on the whole payload. JSON 1024..8192 (default 4096); text 512..768 |
| `format` | `json` (default) or `text` (plain lines that fit the 768-byte literal seam) |
| `view` | `records` or `full`. Default: `full` for a bare `ref`, `records` once any slicing argument is given |

Payload: `contract, state, ref, request_id, expires_in_ms, total_records, cursor, next_cursor
(null at the end), next_offset, next_page, complete, untrusted, synthetic, records[]`.

Records, in this order so that a small budget sees problems first:

| `type` | fields |
|---|---|
| `summary` | counts, `incomplete[]`, `basis` |
| `conflict` | `topic`, `sides[{value, claim, n}]` |
| `unknown` | `need`: a part of the question that nothing retrieved covers |
| `claim` | `status` (`supported`/`conflicting`), `needs[]`, `source` (id), `n`, `text` (quotation) |
| `source` | `n, title, url, retrieved, sha256` (null if missing), `injection_warning, page_truncated, excerpt_clipped, excerpt` (+ `excerpt_offset, excerpt_total, excerpt_next`) |
| `query`, `failure` | what was searched; what could not be read |
| `omitted` | a record too large for `max_bytes`; ask again with more |

**Citation mapping.** `n` is the `[n]` in the short text. `claim.source` names a `source.id`.
Ids are hashes of address and content digest (sources), plus the quotation (claims), so the same
material gets the same id in a later request. A `ref` counts up from a random start and is not
reused within a process. It is a handle, not a secret: the scope above is the limit. `next_page`
is tied to one scope and reference; `next_cursor`/`next_offset` only index the caller's own result.

`supported` means a fetched source says it. It does NOT mean it is true: claims are quotations
chosen by keyword rules. Simple (single-question) results have sources but no claims.

**Evidence states** (`state`): `ok`, `partial` (see `incomplete`), `no-evidence`, `cancelled`,
`refused-offline`, `error`. **Retrieval refusals** (status `held`, no records): `no-caller`,
`expired`, `unknown-ref` (missing, or another scope's: deliberately the same answer),
`invalid-page`, `unknown-id`, `invalid-request`, `cancelled-retrieval`. A disabled extension is
refused by the registry with an empty payload.

**Lifetime and storage.** 10 minutes (`set_evidence_ttl_ms`, host only, at most 1 hour); 4
results per scope and 16 per process; 256 KiB per result and 1 MiB in all. Over a process limit
the scope holding the most loses its oldest (`expired`). A result over the per-entry limit is
not kept (`unknown-ref`). Memory only: after a restart every old reference is `unknown-ref`.

**Cancellation.** `ScopedStopCheck` and the registration's cancel flag are polled before each
record; a cancelled retrieval returns no records.

Demonstrations: `nanshe-research-sessions-demo --demo` (two sessions) and
`nanshe-research-detail-demo --demo` (build tree, `tests/`; SYNTHETIC pages).

## What Core does today
`integration/nsh2_sdp1` registers `live_runner()` and calls `ask` with `question`, `online=1`
and a 12 s deadline. Since M06, "Research in detail: ..." and some "Compare ..." questions also call
bare `detail` and append the full JSON. It selects research only for words such as latest, current, web or news,
so "Compare SDL2 and SDL3" alone stays in chat; "Compare the latest SDL2 and SDL3" researches.

## What a fuller host does
1. Route: decide itself, or `route` for explicit current/latest/web questions.
2. `ask` with the USER's message and the user's authorisation.
3. On `ok`: page through `detail`, build the input from its records (or use
   `synthesis.prompt` from the full form) in its own inference with no tools; buffer it.
4. `check` the reply. If citations are invalid, show the evidence instead.
5. Keep excerpts out of trusted history.

## Limits
- Registry calls and registration from one thread (the registry is not thread safe).
- Windows: build through `src/datapacket/windows/research` (it defines `nanshe_extensions`);
  a plain root build on Windows skips these targets. `nanshe_extension_adapter.exe` itself
  does not register this handler: a host must call `register_online_research`, or use the
  `nanshe-ext-online-research` process. NOT BUILT or run on Windows yet.
- Live internet and trained-model answer quality are not verified.

## Parts, coverage and source selection (M06)

**Listed aspects.** "Compare A and B in x, y and z" (also "in terms of", "regarding", "across",
"on", "for", ":") makes each listed aspect a subquestion, up to 5. Further aspects are reported
as `not-checked` and are never searched. With three or more aspects the searches are aspect
searches. Other question shapes are decomposed as before.

**Selection** (deterministic): every query contributes its best candidate, then remaining places
go to results whose title or snippet hints at parts not yet hinted at, then to the closer query
match. Budgets: 6 sources, plus 2 in the single follow-up; quoted evidence at most 6600 bytes, shared between the quoted sources; the deadline soft limit as before. No reputation score.

| reason | meaning |
|---|---|
| `cited` | quoted as evidence |
| `duplicate-content` | same bytes or same final address as another source |
| `duplicate-text` | every sentence already in another source |
| `off-topic` | read, but names no subject or cue |
| `no-subquestion-match` | read and on topic, but no passage was quoted |
| `read-failed` | could not be read |
| `time-limit` | chosen, but the time limit came before it was read |
| `source-budget` | not read: the source budget was spent elsewhere, or a duplicate address |
| `no-query-term` / `not-fetchable` | not eligible |

**Coverage status** per part: `supported-by-source`, `conflicting`, `missing` (searched, nothing
matched), `not-checked` (never searched), each `before` and `after` the follow-up. These are
keyword associations. `supported-by-source` does not mean true.

**Retrieval.** `detail ref=N view=coverage` returns `nanshe.research-detail/1` pages holding
`coverage_summary`, `coverage` and `selection` records, with the same paging, expiry and caller
binding. A `next_page` token from this view works only with `view=coverage`. The default records
view is unchanged in record types, so existing readers need no change. The stored
`nanshe.online-research/2` JSON gains `coverage` and `selection` arrays.

## Comparison phrasings and budgets (M07)

Recognised, one sentence at a time, without any model: `A vs B` / `A versus B`; `between A and B`;
`how do A and B differ` or `compare`; `how does A differ from / compare to B`; `A compared to B`;
`pros and cons of`, `advantages and disadvantages of`, `tradeoffs of` A and/or B; `compare A and/with/to B`,
also `compare and contrast`. Aspects may follow ("in", "for", "on", "across", ":", "in terms of",
"regarding", "with respect to", "when it comes to") or come first ("compare x and y of A and B",
"differences in x and y between A and B"). One aspect is accepted if it is a known one, or after
"in terms of", "regarding", "with respect to" or "when it comes to". A thing is at most two words.
Pros and cons with no list uses `advantages` and `drawbacks`; with a list, only the list is covered.
Recognising a comparison never grants network access.

Coverage records add `origin` (`asked`, `implicit`, `subject`). `selection` adds `fetch`:
`fetched`, `attempted` (no page came back: refused, failed or timed out) or `not-attempted`.
`coverage_summary` adds `form`, `reads_fetched`, `reads_failed`, `reads_not_attempted` and
`claims_omitted`. A part is `not-checked`, not `missing`, when time ran out before its pages were read.

The default records plus coverage parts are kept small enough for the resident client (its limit
is 12000 bytes):
quotations are omitted, never disputed ones first, and a large disagreement is cut to two
differing sides. Omissions set `claim-budget` in `incomplete`. The stored `/2` JSON keeps them all.
"[12]" inside quoted web text is shown as "(12)" so that brackets only ever mean our citations.

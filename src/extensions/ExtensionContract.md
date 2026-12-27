# nanshe.extensions/1 contract

This is the frozen M01 registry contract plus the M02 Core-facing callable adapter. It is not a new wire protocol and does not replace `nanshe.resident-client/1`.

## Registry

Trusted built-in identifiers:

| id | Owner | Default enabled | Availability |
|---|---|---|---|
| `pdf_workspace` | Grok | yes | available only when PDFium is compiled and `NANSHE_WIN_RESEARCH_PDF_EXTRACT=1` |
| `local_notes` | Grok | yes | always available |
| `online_research` | Claudia, after registration | no | unavailable until Claudia registers a handler |
| `local_files` | Grok | yes | always available |
| `project_context` | Grok | yes | always available |
| `git_workspace` | Grok | yes | always available |
| `build_evidence` | Grok | yes | always available |
| `evidence_integrity` | Grok | yes | always available |

Unknown identifiers return `status=error` and `detail=unknown extension`.

## Persistent enabled state

State directory is caller-supplied. The adapter reads and writes `extensions.txt`:

```
NSEXT1
pdf_workspace 1
local_notes 1
online_research 0
local_files 1
project_context 1
git_workspace 1
build_evidence 1
evidence_integrity 1
```

`1` means enabled, `0` means disabled. Missing file means the defaults above. Enable/disable persist immediately and do not load or restart an inference model. One writer at a time. Concurrent writers are not coordinated.

`status` also writes `extensions.status` in the same directory.

## Status surface for future VCCC switches

```
nanshe.extensions/1
id=pdf_workspace available=yes enabled=yes availability=available
id=local_notes available=yes enabled=yes availability=available
id=online_research available=no enabled=no availability=unregistered
id=local_files available=yes enabled=yes availability=available
id=project_context available=yes enabled=yes availability=available
id=git_workspace available=yes enabled=yes availability=available
id=build_evidence available=yes enabled=yes availability=available
id=evidence_integrity available=yes enabled=yes availability=available
```

VCCC can treat `enabled` as the ON/OFF boolean and `available` as whether the switch is usable.

## Request

C++: `nanshe::extensions::ExtensionRequest`

```
contract = nanshe.extensions/1
id       = local_notes
op       = add | list | search | <extension-defined>
state_dir = <directory>
args     = key/value map
```

`local_notes` arguments:

- `add`: `workspace`, `text`
- `list`: `workspace`
- `search`: `workspace`, `query`

`pdf_workspace` arguments are the existing B11 operator tokens, passed as `argv0`, `argv1`, ... or as `op` plus remaining args.

`online_research` arguments are defined by Claudia after registration. Suggested keys: `question`, `online` (`0`/`1`), `workspace`.

`local_files` is read-only. Required argument: `root` (authorised workspace). `workspace` is accepted as an alias for `root`. Optional `path` is relative to that root and defaults to `.`.

- `list`: list files and directories under `path`, bounded traversal
- `inspect`: `path` metadata with size, type and modification time
- `read`: `path`, optional `start` and `end` 1-based line numbers
- `search`: `query` against filenames and file contents; matches include `path` and `line`

Payload lines use `ENTRY`, `META`, `READ`/`LINE`, `MATCH` and `SEARCH`. Out-of-workspace paths, reparse points, oversized files, credential names and binary content return `status=error`.

`project_context` is read-only and reuses `local_files` confinement and traversal. Required argument: `root`. Optional `path` defaults to `.`.

- `overview`: discover manifests, source directories and documentation entry points
- `lookup` or `context`: `query` or `symbol`; return line-numbered excerpts and related files

Payload lines use `OVERVIEW`, `MANIFEST`, `DIR`, `SOURCE`, `DOC`, `LOOKUP`, `EXCERPT`, `LINE`, `RELATED`, `MATCHES`, `ANALYSIS` and `TRUNCATED`. Matching is deterministic text search. Semantic symbol resolution is unsupported. Unknown queries return `status=held`. Generated, binary and third-party trees such as `build`, `.git` and `vendor` are skipped.

`git_workspace` is read-only. Required argument: `root`. Optional `path` and `rev`/`query`. Revisions are limited to `HEAD`, `HEAD~N`, hex IDs, `WORKTREE` and `STAGED`.

- `status`, `identify` or `changes`: repository root, branch, HEAD, detached/shallow/unborn/clean state, and staged/unstaged/untracked paths
- `log`: bounded recent commits with full and short IDs
- `show` or `diff`: changed files and bounded diff excerpts for a selected local commit or working-tree change

Payload lines use `REPO`, `BRANCH`, `HEAD`, `DETACHED`, `SHALLOW`, `CLEAN`, `STAGED`, `UNSTAGED`, `UNTRACKED`, `COMMIT`, `FILE`, `DIFF`, `COUNTS` and `TRUNCATED`. Non-Git roots return `status=held` and `STATE kind=non-git`. Invalid revisions and out-of-workspace paths return `status=error`. Git inspection uses a fixed allowlisted non-shell `git` invocation on Windows and Linux with optional locks disabled. User-supplied Git arguments are refused. Diff text remains untrusted evidence.

Trust model: inspection treats every repository as untrusted. User and system Git configuration are ignored (`GIT_CONFIG_NOSYSTEM`, empty global config). Repository-local filters, aliases, pagers, external diffs, credential helpers, hooks, fsmonitor and SSH commands are neutralised before any inspect command. Repository `include` / `includeIf` configuration is refused. The Git process receives a minimal environment, discarded stderr, non-inherited handles or file descriptors, a bounded timeout and process-tree termination. Tracked `.env`, `.env.*`, SSH private-key names, credential stores and similar designated sensitive paths may appear as redacted `FILE` names; their contents are excluded from `diff` and `show`. Path arguments that use Git pathspec magic (`:`) or name a sensitive file are refused. Failed Git diff or show commands return `status=error`.

Legitimate workflows affected by ignoring user or system Git settings: global excludes, `core.autocrlf`, `safe.directory`, user aliases, credential helpers and Git LFS or other filters installed only in user/system config. Filtered files may appear modified. Inspection of a repository owned by another user may be refused by Git because `safe.directory` from user config is not applied.

`build_evidence` is read-only. Required argument: `root`. Optional `path`.

- `discover`: bounded inventory of CTest/JUnit XML and CMake/build logs
- `summary`: pass/fail/skip counts, skipped names, and complete/partial/stale/malformed/missing state
- `failures`: bounded failing test names and diagnostic excerpts
- `diagnostics`: bounded compiler errors and warnings with source file and line when parseable

Payload lines use `DISCOVER`, `EVIDENCE`, `SOURCE`, `SKIP`, `FAIL`, `DIAG`, `COUNTS`, `STATE`, `BUILD` and `TRUNCATED`. XML DTDs and external entities are refused. Incomplete logs never produce `BUILD observed=succeeded` merely because no errors were visible. Missing evidence returns `status=held`.

`evidence_integrity` is read-only. Required argument: `root`. Optional `path`.

- `discover`: bounded inventory of evidence ZIPs, SHA-256 sidecars, manifests and receipts
- `verify`: stream SHA-256 of archive bytes, compare the declared sidecar digest, and inspect ZIP central-directory structure
- `receipt`: report local receipt/manifest identities and whether referenced local bytes can be verified
- `summary`: return `VERIFIED`, `MISMATCH`, `INCOMPLETE` or `UNSUPPORTED` with explicit reasons

Payload lines use `DISCOVER`, `PACKAGE`, `HASH`, `SIDECAR`, `ZIP`, `ENTRY`, `RECEIPT`, `CLAIMED`, `STATE`, `NOTE` and `TRUNCATED`. A matching SHA-256 proves byte consistency with that checksum, not authorship or remote publication. A checksum sidecar must name the ZIP basename; a hash-only sidecar or a sidecar that names another file is `UNSUPPORTED`. Claimed commit/tree values are reported as unverified assertions. Unsafe paths, duplicate entries, encrypted entries, truncated archives and oversized declarations are refused. Archives are not extracted. Bounded folder verification always retains the aggregate `STATE`, `NOTE` and `TRUNCATED` footer, and the reported reason follows the worst package.

CLI equivalent:

```
nanshe_extension_adapter invoke --state <dir> --id local_notes --op add --workspace <dir> --text "Willow research note"
```

## Response

C++: `nanshe::extensions::ExtensionResponse`

```
nanshe.extensions/1
ok=yes|no
status=ok|refused|held|error
id=<id>
detail=<text>
exit_code=<n>
payload:
<extension output>
```

| Condition | status | exit_code |
|---|---|---|
| success | `ok` | 0 |
| disabled | `refused` | 2 |
| unavailable or unregistered | `held` | 2 |
| unknown id, bad request, persist failure | `error` | 1 |
| extension-defined no-match | `held` or `error` | 2 or 1 |

Disabled invocation is refused before the extension runs. Enablement does not load a model.

## Core callable bridge

Include `src/extensions/ExtensionApi.h` and compile `src/extensions/ExtensionApi.cpp`.

```
list_extensions(state_dir)
inspect_extension(state_dir, id, out)
set_extension_enabled(state_dir, id, enabled)
invoke_extension(request)
status_text(state_dir)
```

OpenAI Core can call these from the resident request path. No NSH2 or SDP1 change is required.

Core M02 currently dispatches `local_notes` and `online_research`. `local_files` uses the same `ExtensionRequest`/`ExtensionResponse` shape. Core state validation already accepts extra identifiers, so a persisted `local_files` row does not break the current Core reader. Routing `local_files` remains an OpenAI Core change and is not part of this Grok batch.

## Claudia registration seam

```
ExtensionRecord descriptor;
descriptor.id = "online_research";
descriptor.name = "Online research";
descriptor.description = "Automatic search, read and cited answer.";
register_extension(descriptor, available_fn, invoke_fn);
```

`available_fn` returns false while online research is offline or otherwise held. `invoke_fn` receives the typed request and returns an `ExtensionResponse`. Retrieved text remains untrusted. The existing `nanshe-research` CLI stays in place. Grok does not rewrite the research controller.

## Concurrency and holds

- Single-writer state directory
- No network listener
- No downloaded plugins
- Production PDF intake remains HELD
- `NANSHE_ENABLE_PDFIUM` remains OFF by default

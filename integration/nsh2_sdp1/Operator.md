# Interactive resident operator | Core M10

From the repository root, the following Linux demonstration uses the real
resident process and llama.cpp with disposable GGUF weights. No downloads,
credentials, live searches or Git changes to your project. It creates a
temporary demo Git repository. Generated Z is intentional.

    cmake -S integration/nsh2_sdp1 -B build/chat -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGGML_NATIVE=OFF -DNANSHE_ENABLE_LLAMA=ON -DNANSHE_ENABLE_NET=ON -DNANSHE_CUDA_BUILD=OFF -DNANSHE_ENABLE_PDFIUM=OFF -DCORE_ROUTE_FIXTURE=ON
    cmake --build build/chat --parallel 5
    python3 -B integration/nsh2_sdp1/operator_demo.py build/chat/nanshe-packet --interactive

Wait for the prompt between requests. In this scripted build try

    /models
    /extensions
    /workspace on
    Inspect project
    Show recent commits
    Review latest commit
    /diag
    /role answer
    /online on
    Research in detail: latest slowpoke release?

When "Research reading" appears, type /stop or press Ctrl+C. Wait for the
terminal result, then try

    What is the latest SDL release?
    /online off
    /status
    /disconnect
    /reconnect
    /history
    /quit

Omit --interactive to run the automatic checks including a full restart.
The temporary demo store is removed on exit. Synthetic release numbers are
fictional. The demo never opts into live research automatically.

## Operator-owned models

Use a separate CPU build with CORE_ROUTE_FIXTURE=OFF. Use a private local
store outside your project, a unique nonzero 32-hex conversation ID and an
authorised GGUF matching the chosen profile. Example for first launch on Linux

    python3 -B integration/nsh2_sdp1/resident_operator.py "$HOME/.nanshe/session1" 1e10851dd3ab45c5a4d052d09be889fe --start build/cpu/nanshe-packet --profile granite --model "$HOME/models/granite.gguf" --catalog "$HOME/models/catalog.json" --workspace "$HOME/projects/demo" --enable local_files,project_context,git_workspace,build_evidence,online_research

For Windows use the matching x64 endpoint and adjacent resident DLL described
in Resident.md. Example syntax only, native qualification pending

    python -B integration\nsh2_sdp1\resident_operator.py "%LOCALAPPDATA%\SalixNanshe\session1" 1e10851dd3ab45c5a4d052d09be889fe --start "%CHAT%\nanshe-packet.exe" --profile granite --model "C:\Models\granite.gguf" --catalog "C:\Models\catalog.json" --workspace "C:\Projects\demo" --enable local_files,project_context,git_workspace,build_evidence,online_research

Replace example paths and key. Omit --catalog for single-model operation.
For two roles see [catalog and planner](ResidentClient.md). The initial
model must match the answer profile. /role answer, /role analysis and
/role auto change subsequent selection. Only the configured ID for each
role is used. Availability is admission preflight, not proof of a successful
load. The console never downloads weights.

--enable creates extensions/extensions.txt exclusively. Omit on subsequent
starts. --workspace creates or matches extensions/workspace.txt. It must
be an absolute canonical local project root. No replacement or arbitrary
path command is accepted. /workspace on activates this root for the current
session. /workspace off disables access. /extensions refreshes the registry.
Only authorise stable, trusted projects without secrets. Project data and
model output are untrusted. Output filtering is not a secrets scanner.
Avoid recording private sessions. /online on allows eligible prompts to reach
the configured provider in a live build. Research defaults OFF after connection
and recovery. No automatic research fallback. PDF and archive verification held.

## Connection and recovery

--start explicitly starts one resident-client bridge. Private launch with
no discovery listener. For a host that already owns an unused bridge, the
alternative is STORE KEY --attach READ_FD WRITE_FD. Pass the child's stdout
and stdin descriptors as inherited exclusive pipes from the trusted parent,
with the initial connecting and ready records unread. See operator_demo.py
for a POSIX example. The host must close its copies after handoff. The console
owns shutdown. No takeover of another live consumer or attachment by PID.
Use matching source versions. Only one console can hold the store lock.

The observe request opts into extensions, planned and progress events.
The registry probe runs the matched executable in metadata-only mode.
No inference worker is started by that probe. The disconnect command retires
the current worker while leaving the bridge available for explicit recover.
Use `/idle`, `/idle off` or `/idle on 120` for the [resident preference](ResidentPolicy.md). Idle expiry defaults to OFF. `/idle on` selects 3600 seconds. The 16-turn limit and mandatory safety retirements still apply. Reconnection creates a new service
epoch, clears accounting, and requires a verified pin. /diag or /diag NUMBER
shows session-local operations, retries and tokens. Previews are provisional.

The console stages delivery by checking correlation, ticket, preview prefix
and digest before issuing the receipt. After settlement it verifies the
committed SDP snapshot and atomically records only the digest in
KEY.operator-pin. /history shows up to four validated committed rows.
Keep the private store protected. Local digests are not authentication.
For existing histories without a marker use --pin with the independently
trusted last digest. A stale pin, uncertain commit or unexpected transport
loss must be reconciled before reopening. No blind replay or automatic retry.

## Comparison coverage and preferences

In the fixture session above, enter these lines one at a time.

    /role answer
    /workspace on
    /extension local_notes off
    /save
    /config
    /online on
    Compare SDL2 and SDL3 in rendering, input handling, API compatibility and migration requirements.
    /diag

The scripted example has conflicting API claims [2] and [3], evidence for
input handling [5] and a migration gap. Append more aspects to see which
ones were never searched. Associations are supplied by the research
adapter and do not establish truth. Ordinary records and opt-in coverage
share six 8192-byte pages and the existing deadline. Missing or inconsistent
coverage leaves validated source records available. The terminal renders
the verified links separately from generated text. The research workflow
accepts up to 200 UTF-8 bytes. Comparison wording never authorises a fetch.

Use /extension ID off to narrow enabled capabilities and /extension ID on
to remove that restriction within current service permissions. /save
atomically replaces KEY.operator.json inside the private store. Restart
with the same key, store and catalog, omitting the create-only --enable.
The saved role requires the same mapped model ID. To recover from a changed
mapping, move the preferences file aside with the console closed. A saved
workspace activates only for the matching workspace configuration digest.
Reconnect clears workspace activation until /workspace on. Online permission
always starts OFF even when saving while online. The demo store is temporary.
Omit --interactive for the automated restart and refusal checks.

## M10 readiness and comparison routes

Use the scripted build above to try the following commands without network traffic.

    /readiness
    /plan SDL2 vs SDL3
    /plan Review latest commit
    /online on
    How do SDL2 and SDL3 differ?
    Differences between SDL2 and SDL3
    SDL2 compared to SDL3
    Pros and cons of SDL2 and SDL3
    Compare and contrast SDL2 and SDL3
    /diag
    /online off

The optional private resident-client/1 plan command takes text and settings
after observe. It calls the same metadata-only endpoint planner used before
submission. No turn, worker switch, fetch, model call or history mutation.
It previews the route and intended role only. Prompt limits, model admission,
workspace validity and file access are checked on submission. Refresh the
registry with /readiness after external changes. A chat plan means no explicit
extension matched. In a NET OFF build the comparison recogniser is only a
refusal path for common forms. A live provider may access the network only
after explicit authorisation. The scripted provider uses local fixture pages.

Registered indicates a linked handler, available is the registry probe and
enabled reflects validated local state. Effective status also applies operator
preferences, workspace and online gates. An unregistered research placeholder
is unavailable even with a saved enable flag. No evidence means no cited answer
was admitted. Partial results can contain reliable source links while leaving
the requested differences unresolved.

### Pending extension compatibility

At this source the Linux backend uses Core GitRead. Windows uses the existing
built-in Git lookup. Executable presence alone does not verify repository
access. Portable Git remains HELD. Keep the workspace root host-bound and
the existing git_workspace status, log and show operations read-only. Hold
the GitRead replacement until shared landing and Linux qualification.

The optional review bit 512 reserves evidence_integrity summary with only
the authorised root, matching the PR 2 request shape. Core reports refused
unavailable and checksums unverified. The operator cannot enable it. Future
activation requires a shared qualified handler, validated state, explicit
permission, bounded payload and verified package attribution. A test result
alone supplies no checksum or commit binding. No NSH2 or SDP1 wire change.

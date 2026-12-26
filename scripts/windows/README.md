# Salix Nanshe — ERIDU Windows CMD tooling

These source-controlled launchers establish the familiar Salix-style ERIDU workflow. Native ERIDU evidence at `3a061d3` confirms CMake configure and **28/28 core/framing/named-pipe CTests PASSED** at `44de664`. The owner supplied genuine 31/31 CTest GREEN at `2072eb4`, including actual DEV server/client process execution. The current candidate separately builds llama.cpp for a CPU-only GGUF probe; it has no native evidence yet. Nanshe is **not yet a Windows inference daemon**.

## Pull and qualification are separate commands

Both launchers dispatch `pull` to a clean-tree check and Git fast-forward only. Dirty or unverifiable status blocks the operation. An attempted pull returns Git's live exit code. It cannot run an endpoint qualification, download a model or attest a native result. A batch file being replaced by Git must execute its return on the same physical CMD line. Never split this line or expand `%ERRORLEVEL%` before the pull completes.

To migrate from a pre-B07 launcher, the first approved update must use Git directly outside the running batch file. An old batch interpreter may otherwise resume in the middle of the replacement file. Do not discard work, delete pack files or repeat a completed update to collect diagnostics.

Only explicit `qualify-b03` runs the historical B03 qualification. Its driver handles pin, prerequisite and test failures. A completed report gets a separate local completion marker. If the script cannot start or never produces that marker, the launcher records the actual bootstrap stage, the observed child status or `not-run`, and up to 16 KiB of startup stderr when available. The CMake fallback requires Git, CMake, PowerShell and a writable known-folder Desktop and temporary directory. A delivery error reports RED and cannot advertise a verified ZIP. Earlier evidence is preserved. Treat all output as private.

### Developer regression

Run `python -I -B scripts\windows\pull_tests.py` from the repository root. The tests create two temporary, local-only Git repositories per case and exercise both entrypoints. No pull runs against the active checkout. With both historical commits available, `--history` additionally reproduces the old byte offset from the Git blobs. The source-pinned `--witness` mode is for a separately admitted Windows launcher check. It uses the existing known-folder and verified evidence writer. It cannot confer B03, model, MSVC or named-pipe acceptance. Run `pull_witness_tests.py` from a committed candidate to exercise its outcome and delivery handling. On Linux the batch trace covers only the recognised commands and models a successful preparation step.

## Native evidence

The canonical entrypoint is `nanshe.bat evidence` at the checkout root or `scripts\windows\nanshe.bat evidence`. Use a VS 2022 x64 Developer Command Prompt with local 64-bit Python 3.9+, Git, Ninja, CMake, CTest, MSVC and Windows SDK. The default pins the current clean local test HEAD and tree. An optional full 40-hex SHA must match HEAD. The driver checks branch, identity and cleanliness again after the attempt. This command never fetches, changes refs, runs sync-model, downloads weights, enables CUDA, installs tools or changes privileges. Keep `sync-model` separate for explicit preparation.

The standalone Debug build uses the existing x64 compiler guard, inspects the CPU bridge command for /W4 /WX and CUDA off, then verifies four AMD64 PE targets. A fresh private TEMP build is retained for diagnosis. Budget 150 seconds for configure, 1200 for build and 1200 for CTest plus bounded probes. Thirteen exact CTests include selector branches, policy, framing, Windows startup with an untrained CPU fixture, peer identity, store, restart, Stop, malformed input, loss, crash and scripted research. A missing, duplicate, skipped or failing case cannot pass. Trained model, CUDA and VCCC tests are explicitly NOT_RUN. A native run only witnesses this scope. Historical B02 and the 15df878 compiler RED retain their own records.

The existing archive writer places a new `Nanshe-Native-<short>-<nonce>.zip` and `.zip.sha256` directly on the Windows Desktop returned by SHGetKnownFolderPath. Keep the archive private. The ZIP contains gate.txt, native.json, the observed bridge command and JUnit when available. The ZIP comment inventories member hashes and sizes. A verified readback checks every CRC, member, ZIP digest and companion. PASS is exit 0, BLOCKED is 2 and RED is 1 or 130 on interruption. A Desktop delivery failure cannot yield PASS. A separately verified temporary recovery pair may be reported, otherwise no attachment is offered. If Python cannot start, the existing CMake bootstrap uses PowerShell and the known folder to preserve the launch failure. Complete loss of bootstrap tools or writable storage prevents a verified archive.

The independent developer suite `python -I -B scripts\windows\nanshe_native_tests.py` exercises both dispatch paths with simulated tool outputs in temporary repositories. It cannot establish Windows acceptance.

## Collect local evidence

From the Nanshe repository root, the shortcut forwards to the existing `scripts\windows\nanshe.bat`. No installation or preparer is needed. This interface requires local Python 3.9+ on PATH as `python` and Git. A missing interpreter or collector blocks startup before a ZIP can be created.

```bat
nanshe.bat collect-evidence
```

The final block gives the result and two absolute paths. To share evidence privately, choose **+ → Add files** in the developer conversation and paste the **ZIP** path into File name. The checksum stays beside the ZIP. Nothing is uploaded automatically. No extraction, extra command or test rerun is needed.

**What it checks**

- The default is the last locally fetched `origin/test`. Its full commit and tree are printed alongside HEAD. Freshness on GitHub is unknown. `nanshe.bat collect-evidence <commit-SHA>` selects a unique 4–40 digit hexadecimal commit on that local history. Either selection must match the clean checkout before and after collection.
- The pinned VCCC commit and tree come from the selected Git blob for `scripts/windows/b02_pairing.json`. The sibling `VirtualCompanyCommandCentre` checkout or local `VCCC_ROOT` must contain those objects. This checks availability without selecting or executing the VCCC working copy.
- The collector records tool versions and the presence of configured GGUF files, without reading weights. It searches the configured archive directory, Desktop and home for the original B02 failure and the most recent matching B02 record. It retains sanitized transcripts and available CTest XML. A saved exit code alone cannot identify the failed command.
- Up to 32 recent named build inputs are considered under those locations and the existing `NANSHE_LOG_DIR` run and archive folders. A stable Desktop ZIP is a fallback when no named inputs exist. The latest standalone CTest log and discovery pair have unknown source identity. An input is bounded to 32 MiB and 128 members. No ZIP is extracted. Private replay and checkpoint files are excluded. Keep all diagnostics private even after redaction.
- A new `sync-model` run records its command marker in its own checksummed logs. An older CTest build without that marker is labelled legacy history. Incomplete runs, missing companions and unverified history cannot establish acceptance. The collector never calls sync, changes Git refs, builds, downloads, starts a model, opens a pipe, or runs acceptance.

**How to read the result**

| Collection result | Meaning |
|---|---|
| PASS (0) | Collection completed and the new ZIP and companion verified. Endpoint and model tests remain NOT RUN. |
| BLOCKED (2) | A prerequisite, source check or input is unavailable. The summary identifies the stage. Available diagnostics are still packaged after startup. |
| RED (1, or 130 for interruption) | A collection stage, integrity check, matching saved run or delivery attempt failed. A storage retry never turns RED into PASS. |

New files are named `Nanshe-Collection-<short>-<nonce>.zip` and `.zip.sha256` in the existing local `NANSHE_ARCHIVE_DIR` or Desktop, with home as fallback if Desktop is absent. The shared B02 writer checks every member, CRC, size, SHA-256, ZIP-comment manifest and companion on disk. If storage fails it retries locally and reports the exact path, or preserves unbundled diagnostics in a fresh temporary directory if possible. Collection ZIPs have no authority to admit a VCCC build. The original B02 native RED remains open. The experimental 0x30 capability remains held.

`nanshe.bat help` shows the interface. Developers run `python -B scripts\windows\nanshe_evidence_tests.py -v` with Git and CMake 3.21+ in a disposable test environment. On Windows this suite runs both shipped launchers through cmd.exe. Other hosts interpret only the reached batch instructions, reject unknown commands and run the real Python collector. That fallback cannot certify Windows execution.

## Commands

Run in a **Visual Studio 2022 x64 Developer Command Prompt**, preferably from the `salix_nanshe` checkout:

```bat
call scripts\windows\prepare-nanshe.bat
call scripts\windows\nanshe.bat status
call scripts\windows\nanshe.bat doctor
call scripts\windows\nanshe.bat configure
call scripts\windows\nanshe.bat build
call scripts\windows\nanshe.bat tests
```

Canonical names are **`prepare-nanshe.bat`** and **`nanshe.bat`**. The originally abbreviated `prepare-nansh.bat` and `nansh.bat` remain as small compatibility wrappers; no new commands should use the abbreviated names. Commands: `help`, `status`, `doctor`, `pull`, `configure`, `build`, `test`/`tests`, `full`, `run "path-to-model.gguf"`, `client`, `coverage`.

`full` is configure + build + tests, **without automatic pulling**. Until the Windows daemon exists, `configure` explicitly uses `-DNANSHE_BUILD_RUNTIME=OFF -DBUILD_TESTING=ON`; it builds `nanshe_core`, a Windows-only named-pipe library, and **31 registered CTests (8 core + 12 frame + 8 Windows pipe integration + 3 Windows process smoke); optional `model-full` adds one model-unavailable contract test (32 total)**, **not** a running chatbot or model-inference binary. `pull` only runs `git pull --ff-only` after rejecting a dirty working tree. No commands delete or clean existing build directories, modify branches, push, elevate privilege, or install a service. `coverage` deliberately exits nonzero until real coverage support is implemented; `tests` deliberately exits nonzero for zero registered CTests. `doctor` uses `cl /?` with standard input closed and prints an explicit completion marker; it does not compile a project or invoke `cl /Bv` without source files.

Environment overrides: `NANSHE_ROOT` (absolute checkout path), `NANSHE_CONFIG=Debug|Release`, `NANSHE_CUDA=OFF|ON`, `NANSHE_BUILD`, `NANSHE_LOG_DIR`, `NANSHE_MODEL` and `NANSHE_JOBS` (positive integer; trusted operator input). Default builds are under `out\win-x64-Debug` or `out\win-x64-Release`, **not** the tracked legacy Linux `build\` directory. Test discovery and output logs go to `%USERPROFILE%\Desktop\SalixNanshe` if Desktop exists, otherwise `out\logs`.

The preparer canonicalizes both its discovered path and Git's reported checkout root through `pushd`/`%CD%`, so `C:/...` and `C:\...` compare correctly. The preparer resolves the checkout from, in order: explicit `NANSHE_ROOT`, repository-relative location when run in-place, current Git checkout, or the **unverified conventional** ERIDU location `%USERPROFILE%\repos\CPP\salix_nanshe`. It fails rather than guessing another repository. Use `call` for the preparer if environment variables must persist in the current CMD session.

## Optional `C:\Tools\scripts` installation

From the checkout, run:

```bat
call scripts\windows\install-eridu-tooling.bat
call C:\Tools\scripts\prepare-nanshe.bat
call C:\Tools\scripts\nanshe.bat status
```

Use `nanshe demo` in one CMD for the fake echo server and `nanshe client` in another CMD to interact with it. `nanshe run` explicitly fails until real GGUF Windows inference exists. Use Ctrl+C in the server CMD for graceful stop. Never confuse fake echoes with AI inference or start it with elevated privileges.

The installer checks `C:\Tools\scripts` already exists, refuses any **different** existing launchers, copies only the two canonical launchers, then byte-compares both with `fc /b`. It will not update differing installed scripts silently. Run the in-repository tools directly to test newer revisions, and deliberately reconcile copied scripts during a later maintenance step.

## Validation status

Owner-supplied ERIDU VS2022 x64 Developer CMD evidence at `e5445bd` confirms that `prepare-nanshe.bat`, `doctor`, and `status` completed successfully with a clean `test` checkout. Owner-supplied ERIDU VS2022 x64 Developer CMD evidence at `f1085a0` confirms native Windows CMake configure, MSVC build and 8/8 core CTests GREEN. The subsequent ERIDU console log at `3a061d3` confirms 26/26 native CTests passed, including all six named-pipe integrations, with Ninja reporting no work to do for that invocation. The DEV-only server/client were compiled, and the two additional pipe tests passed at `44de664` (28/28 total). The new process harness and Unicode argument handling passed on ERIDU at `2072eb4`: 31/31 native CTests, zero failures. The opt-in llama.cpp model probe has **not** been built on Windows.

The canonical environment variables now use `NANSHE_` (for example `NANSHE_ROOT`). The preparer accepts the earlier `NANSH_` variables as fallback inputs; the new runner exclusively uses canonical names.

The new `nanshe.windows_process.echo`, `empty`, and `unicode` CTests launch the actual DEV server/client in separate Windows child processes (no model loading), verify response and exit codes, and terminate hung children on a bounded timeout. No interactive terminal automation or production service validation is implied.

## Opt-in model build (pending first MSVC validation)

`call scripts\windows\nanshe.bat model-full` configures `out\win-x64-Debug-llama`
with `NANSHE_ENABLE_LLAMA=ON`, `GGML_CUDA=OFF`, `GGML_NATIVE=OFF`,
builds the pinned bundled llama.cpp and all tests, then runs the guarded
CTest suite with saved Desktop logs. This is separate from the ordinary
`nanshe full` build and should register 32 Windows tests. No GGUF file
is needed to compile or test the unavailable-model contract.

After successful model build, `call scripts\windows\nanshe.bat model-probe
"C:\Models\your-model.gguf" "Hi"` runs a CPU-only raw one-turn completion
on a locally supplied GGUF. It does NOT install a service, use CUDA, expose
network listeners, add tools or keep a chat history. The command should
not be attempted with unknown/untrusted model files. This probe and the
separate model runtime have not yet passed an ERIDU compiler gate.

## CPU-only model compiler gate - 15 December 2026

**CUDA is not required. A GGUF model is not required to build or run CTests.**
The normal `nanshe full` command remains the 31-test Windows core/transport
workflow. The opt-in `nanshe model-full` command builds bundled llama.cpp
for CPU inference, using `GGML_CUDA=OFF`, and adds one no-model contract test
(32 expected if the entire compilation succeeds). Only `model-probe` later
requires an owner-provided `.gguf` file to perform real generation.

Original ERIDU RED at source `bac0082`: CMake configured, but MSVC reported
`ggml-opt.cpp(280): error C3861: 'strlcpy': identifier not found`.
Source `a692d52` replaces that call with the vendored library's own
`ggml_set_name`, which bounds and terminates the name. This is a source
candidate only; do not record the CPU llama.cpp build as GREEN until a new
ERIDU run confirms it. The CMake assembler policy and ccache messages in the
original output were warnings, not the build-stopping error.

Retest from an existing clean `test` checkout in VS2022 x64 Developer CMD:

```bat
git pull --ff-only
git log -1 --oneline
call scripts\windows\prepare-nanshe.bat
call scripts\windows\nanshe.bat model-full
call scripts\windows\nanshe.bat status
```

The build is incremental and stays in the isolated `out\win-x64-Debug-llama`
directory; no reset, clean, toolchain installation or model download is needed.
Save the original console and test logs even if compilation fails again.

## 15 December 2026 - Granite 3.3 chat formatting candidate

Accepted source `82920d7`: real CPU-only `model-full` 32/32 CTests GREEN,
and a successful raw GGUF generation on the ERIDU Intel CPU. The current
candidate adds `nanshe_granite_text_chat` (vendor-independent), 10 format
contracts, and one additional offline llama.cpp formatter equivalence CTest.

Expected new registration: **41 normal CTests**, **43 model CTests**. This
candidate has no native ERIDU validation yet. It does not require CUDA or a
model to build; a trusted compatible Granite GGUF is needed only for the
separate runtime instruction test. Use:

```bat
git pull --ff-only
git log -1 --oneline
call scripts\windows\prepare-nanshe.bat
call scripts\windows\nanshe.bat model-full
call scripts\windows\nanshe.bat status
```

If the full **43/43** gate passes, the separate opt-in instruction test is:

```bat
call scripts\windows\nanshe.bat model-chat "C:\Models\example-model.gguf" "Hello, please introduce yourself."
```

`model-probe` stays raw and unchanged. `model-chat` is an explicitly
limited single-user-turn, no-tools Granite 3.3 feature, not a persistent
chat service. Unsupported models/templates fail without fallback. Save
original RED/GREEN logs and do not clean/reset the checkout.

## 15 December 2026 - Granite chat model-probe include path RED

At tested source `9976f87`, owner-native ERIDU MSVC configuration passed but
`nanshe model-full` failed compiling `src/platform/windows/NansheModelProbeMain.cpp`
with `fatal error C1083: Cannot open include file: 'llama.h'`.
This is NOT a missing CUDA toolkit or GGUF model. The probe now uses the
llama.cpp public API directly for an offline template-conformance CTest,
while its CMake target only linked the Nanshe adapter library, whose llama
dependency is PRIVATE. Consequently the probe did not inherit the vendored
public header include directories.

Source commit `ce426a9` fixes this minimally by explicitly linking the
`nanshe-model-probe` target to the pinned `llama` target as well.
The new source is NOT yet MSVC validated. Further compiler or test failures
may be uncovered once this error is corrected.

Retest on ERIDU from the existing clean test checkout with
`git pull --ff-only`, `git log -1 --oneline`,
`call scripts\windows\prepare-nanshe.bat`, and
`call scripts\windows\nanshe.bat model-full`. Expect 43 CTests only if
the model build succeeds. Run `nanshe model-chat` with the existing
local Granite GGUF only after a 43/43 pass, preserve all original output,
and do not clean/reset or install anything.

## Model-over-pipe one-shot acceptance gate (not persistent listener)

The current candidate adds `nanshe model-loopback`, a single-process,
**one request only** real named-pipe exchange using a loaded Granite 3.3
model and an extended, capped client response-header wait. The server model
thread is joined, but inference itself is not cancellable; do not call this
an always-on service or run it unattended. The original OpenBSD listener
had no reliable service stop and performed generation on its acceptance
thread. See `docs/OPENBSD_LISTENER_LESSONS.md` for the separation design.

First run **only** the CPU compilation and full CTest gate:

```bat
git pull --ff-only &&^
git log -1 --oneline &&^
call scripts\windows\prepare-nanshe.bat &&^
call scripts\windows\nanshe.bat model-full &&^
call scripts\windows\nanshe.bat status
```

The new expected result is **47/47 CTests** (44 in the no-model build), not
yet native-tested. Preserve original RED/GREEN logs and do not reset/clean.
Only after a genuine 47-test GREEN should the owner independently choose
to run the opt-in local model-over-pipe pilot with the existing Granite GGUF.
No CUDA installation, GGUF download, merge or cloud spend is required.

## One-command developer workflow - 15 December 2026

From the existing clean Nanshe checkout in the **VS2022 x64 Developer CMD**:

```bat
call scripts\windows\nanshe.bat sync-model
```

The explicit `sync-model` command reuses the existing guarded `pull`
action (rejects a dirty checkout; uses `git pull --ff-only`), prints the
exact new Git SHA, refreshes the Nanshe environment, calls the *existing*
`model-full` configure/build/CTest pipeline, and finishes with `status`.
It stops on the first failing command. It **does not** launch a GGUF or
model-backed pipe, change branches, reset/clean the source, install CUDA,
run agent tools or merge a PR.

`nanshe full` is still the ordinary portable-core/transport build and
tests with no implicit pull, while `nanshe model-full` runs the opt-in
CPU llama.cpp build and the complete test suite in the separate model
directory, also with no implicit pull. Neither command is silently changed.
The existing CTest registrations own their categories; no duplicate test
runners or re-registration were added just to create this shortcut.

The native source `1eeddae` passed **47/47 CTests**, zero failures, on
ERIDU at the prior validated checkpoint. The new `sync-model` command
itself has not yet been invoked on ERIDU after this change. It is therefore
a new, small batch-workflow acceptance gate, not a newly accepted native
result. A real Granite named-pipe loopback remains a separate controlled
runtime experiment.

## Exact-source acceptance (`accept-pinned`)

```bat
call scripts\windows\nanshe.bat accept-pinned <40-character commit SHA>
```

- Before anything is built, `nanshe_source_pin.py check` requires `HEAD` to be exactly that
  commit and `git status` to show no tracked change and no untracked file. Otherwise it stops
  with exit code 4 and lists what it found. It never pulls, fetches, resets, cleans or checks
  out; a remote branch that moved on is reported, not followed.
- Then it runs the same CPU llama build and CTests as `sync-model`, re-checks the pin after
  the build, records a read-only byte diagnosis of `tests/fixtures/vccc`, and runs the
  chat-tools operator probe (`nanshe_operator_probe.py`: staged reading, request issue,
  captured VCCC consignment import and acknowledgement) with the saved Granite profile.
- Evidence (pin records, console, CTest logs, probe transcript, model answers for human
  review) goes into the usual unique Desktop ZIP.
- Exit codes: 0 pass, 1 build/CTest, 2 usage, 4 source pin, 5 operator probe.

## Private active_model configuration (not in the public repository)

The model alias resolves from `NANSHE_MODEL` if explicitly set, then from
a plain-text file in the current Windows user's
`%LOCALAPPDATA%\SalixNanshe\active_model.txt`. No computer-specific
model path is stored in tracked source files or public examples.

Configure the locally installed model once, from VS2022 Developer CMD:

```bat
call scripts\windows\nanshe.bat set-model "FULL_LOCAL_PATH_TO_MODEL.gguf"
```

The `set-model` command requires that the file already exists, writes only
to per-user Local AppData **outside the Git checkout**, then reads back
and checks the recorded path. It neither downloads nor loads a model.
The path isn't echoed in the success message.

Thereafter the intended separate, supervised single-request check is:

```bat
call scripts\windows\nanshe.bat model-loopback active_model
```

An optional prompt remains supported:
`call scripts\windows\nanshe.bat model-loopback active_model "Hello"`.
An explicit model filename still works, overriding the alias for that
invocation. If an explicit `NANSHE_MODEL` environment variable is defined,
it takes precedence over the private local config. The `sync-model`
build/47-case CTests remain model-free and unaffected.

The model-alias workflow is new source-only functionality; it needs
a real ERIDU Developer CMD check before claiming native success. Historical
commits retain their original content; removing a path from current source
doesn't rewrite previously published Git history.

## Conversation-history contract (new source candidate)

The existing guarded `sync-model` command also picks up twelve
`nanshe.history.*` CTests in the portable core test suite. The new
expected CPU-model total is **59**, comprising the previous accepted 47
plus twelve bounded history contracts. The `ConversationHistory` object
does not start or connect to a model, Windows named pipe, session database
or persistent listener. Native ERIDU validation remains pending; see
`docs/CONVERSATION_HISTORY_V1.md`.

The `active_model` one-shot Granite-over-pipe runtime test has separately
passed on the user's machine with a private Local AppData configuration.
That success does not validate the new history code or multi-turn
conversational continuity.

## Bounded inference dispatch source gate

The current C++17 model-free admission queue adds 17 CTests to the
existing native suites (nanshe.dispatch.*), bringing the expected
CPU-only model-full total from 59 to **76** (ordinary full: **73**).
All new cases passed a strict g++ portable precheck; source still
requires ERIDU x64 MSVC acceptance. The dispatcher does not load a
model, spawn a listener, use agent tools or retain session history.

From the clean checkout in VS2022 x64 Developer CMD:

```bat
call scripts\windows\nanshe.bat sync-model
```

Require actual 76/76 CTests and zero failures. Preserve original
RED/GREEN console logs. Do not chain a GGUF runtime probe to this
queue-validation step. See `docs/INFERENCE_DISPATCH_QUEUE_V1.md`.

## One-worker lifecycle source gate

The core now includes a separately tested **model-free** worker
lifecycle with exclusive `IEngine` ownership, a single execution
thread, bounded futures and drain/discard shutdown semantics. It
does not start an always-listening Windows service or call llama.cpp
in native tests. Sixteen new `nanshe.worker.*` CTests are registered,
for **92 expected CPU-model tests** (89 normal no-model Windows tests).
Local g++17 strict precheck 16/16 GREEN; exact-source ERIDU MSVC
validation remains pending.

Run from the clean VS2022 x64 Developer CMD checkout:

```bat
call scripts\windows\nanshe.bat sync-model
```

Do not chain a model-loopback experiment. Stop on compilation or
CTest failure and preserve original logs. `stop_and_join` is blocking
and does not interrupt a live model decode; it guarantees engine
lifetime only. See `docs/INFERENCE_WORKER_V1.md`.

## Per-run evidence bundle (new source candidate)

`sync-model` automatically captures the complete CPU build/test
transcript under a unique run directory, stores the actual CTest output
and discovery files inside that directory, and packages the run to the
Desktop with integrity checks. You should only need to upload
`console_output.txt` and `Nanshe_Evidence.zip` from the Desktop.
The full command transcript is replayed in the terminal after the
pipeline returns; it is not streamed live during compilation. RED
build/test results are packaged without suppressing the original error
status. Prior run archives are preserved, and user-specific paths remain
outside public source control.

For the existing root-level scattered CTest files, explicitly run
`call scripts\windows\nanshe.bat archive-legacy` once. They are
moved into an identified legacy directory only **after** ZIP and
SHA-256 verification. It does not build/test, and its console_output
file marks it as historical evidence.

The archive CMake test adds one to the existing suite; expected next
native opt-in CPU `sync-model` is **93/93** (92 prior candidate + 1).
See `docs/NANSHE_EVIDENCE_WORKFLOW.md` for archive structure, privacy,
and restore details.

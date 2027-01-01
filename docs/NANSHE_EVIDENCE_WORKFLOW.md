# Nanshe evidence packaging v1 (Windows Developer CMD)

This is a development-log workflow, not an inference service or a model
runtime feature. It uses CMake's bundled ZIP support; no Python, PowerShell,
third-party ZIP executable, CUDA or additional external service is required.

## The normal one-command workflow

From the clean Nanshe source checkout in VS2022 x64 Developer CMD:

```bat
call scripts\windows\nanshe.bat sync-model
```

The existing guarded fast-forward, revision display, CPU-only
configure/build, **all CTests**, and final status still execute in order.
This action now creates a unique, timestamped run ID before the pull, such
as `NANSHE-20261216-121530-a1b2c3d4`. The complete CMD output for that
workflow is captured in a per-run `console_output.txt` and replayed to the
terminal after the build/test command finishes (not streamed during the
build). The CTest discovery and result logs are created inside the **same
run folder**, including on a failed test run. On any build/test failure,
later steps are not run; the original error exit code is preserved.

New local folder layout:

```text
Desktop/
    Nanshe_Evidence_NANSHE-YYYYMMDD-HHMMSS-xxxxxxxx.zip <-- unique upload
    Nanshe_Evidence_NANSHE-YYYYMMDD-HHMMSS-xxxxxxxx.zip.sha256
    console_output_NANSHE-YYYYMMDD-HHMMSS-xxxxxxxx.txt <-- matching log
    console_output.txt                 <-- latest alias; may be overwritten
    Nanshe_Evidence.zip                <-- latest alias; may be overwritten
    Nanshe_Evidence.zip.sha256
    SalixNanshe/
        runs/
            NANSHE-YYYYMMDD-HHMMSS-xxxxxxxx/
                console_output.txt
                ctest-discovery-....txt  (if CTest was reached)
                ctest-....txt            (if CTest was reached)
                manifest.txt
                checksums.sha256
        archives/
            Nanshe_Evidence_NANSHE-...zip
            Nanshe_Evidence_NANSHE-...zip.sha256
        legacy/                           (opt-in organization only)
```

Each run now also publishes a **uniquely named ZIP, .sha256 sidecar,
and matching console transcript directly to the Desktop**. These three
filenames include the existing 31-character timestamp-and-nonce run ID;
they are not RFC-standard GUIDs. Collision checks fail closed, and the
original archive is checked against the Desktop copy by SHA-256.
Upload the same-ID ZIP and console pair; they do not overwrite any
earlier run. The old fixed-name pair remains as a convenient latest alias.

The archive contains exactly one run directory, its full captured
transcript, every generated text log, an outcome/exit-code/source-HEAD
manifest and SHA-256 checksums of the original logs. The ZIP is validated
before publication. Every run keeps a **distinct immutable ZIP** under
`archives`; only the convenient latest two Desktop files are refreshed.
Existing runs, previous ZIPs, and their original logs are not deleted or
overwritten.

Do not confuse the summary file/manifest with an independent test PASS:
only actual CTest output supports a CTest status. Even a RED build creates
an evidence ZIP if the archiver can run. If packaging itself fails, the
unpacked run directory remains intact and the command reports RED.

`NANSHE_ARCHIVE_DIR` can override the Desktop destination, for example
if the Desktop has been redirected. The default log root remains
`%USERPROFILE%\Desktop\SalixNanshe`. These are user-local files,
**outside Git**. Never commit evidence or workstation paths to the public
Nanshe repository. Logs can still contain personal absolute paths and
should be shared only with the intended recipients.

## Organize the historical scattered test files once

This is an explicit action, **not automatic during sync-model**:

```bat
call scripts\windows\nanshe.bat archive-legacy
```

It collects the earlier ungrouped `nanshe-ctest-*.txt` files into a
dedicated historical run, copies and hashes them, generates and verifies a
ZIP, then moves originals into `SalixNanshe\legacy\<run-ID>`. Originals
are not moved until the archive exists and every byte-for-byte check
passes. If a source changed during staging or a destination collides,
the organizer stops rather than deleting it. The run-folder copies and
immutable ZIP remain available for inspection.

The Desktop pair after `archive-legacy` represents **historical evidence**,
not a newly executed native test. Its `console_output.txt` states this
explicitly. Execute a new `sync-model` run afterwards when you want the
latest current test result in the upload pair.

## Native gates

The last accepted owner-native CPU build is **76/76** CTests on
`e22dbb1`. The newer worker-lifecycle source adds 16 cases (92 expected),
and this evidence-archive contract adds one further CTest. The next native
CPU-model suite therefore expects **93** CTests; the normal no-model
Windows suite expects **90**. The evidence-contract fixture itself tests
ZIP construction, source SHA, file integrity, stable Desktop outputs,
immutable older archives, unsafe IDs, missing logs and opt-in legacy
migration using synthetic local files. Its strict CMake test passed
locally on Linux; the entire source candidate is **not yet verified on
ERIDU**.

Neither `sync-model` nor `archive-legacy` loads a GGUF or starts a
persistent listener. PR #1 stays draft and unmerged.

## Latest native status (2026-12-16)

The owner-native 112/112 CTest suite was accepted at source `c53eec4`.
A later candidate `21c7415` failed MSVC compilation on a missing Granite
formatter declaration before the 117 expected CTests could run. The
include-only fix is committed at `d12dbcf`. This evidence-naming change
is a separate new candidate, not yet owner-native tested. Preserve the
failed run archive and validate the complete new gate before acceptance.


## Separate real Granite replay evidence

The optional replay-model action archives real GGUF conversation
outputs into the same run-ID-protected Desktop ZIP/log/sidecar layout.
Its status is separate from native CTests; a successful process exit
never certifies factual accuracy, long-range memory or security.
The raw user prompts and answers are PRIVATE and never go into public
source control. No polling or unapproved network activity is introduced.

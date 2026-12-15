# Salix Nanshe — ERIDU Windows CMD tooling

These source-controlled launchers establish the familiar Salix-style ERIDU workflow. They are **not evidence that Nanshe currently builds on Windows**. The source daemon is still OpenBSD-only and the repository has no application-owned CTest registration at this baseline.

## Commands

Run in a **Visual Studio 2022 x64 Developer Command Prompt**, preferably from the `salix_nanshe` checkout:

```bat
call scripts\windows\prepare-nansh.bat
call scripts\windows\nansh.bat status
call scripts\windows\nansh.bat doctor
call scripts\windows\nansh.bat configure
call scripts\windows\nansh.bat build
call scripts\windows\nansh.bat tests
```

The required preparer name is **`prepare-nansh.bat`** (as requested), and the companion runner is **`nansh.bat`**. Commands: `help`, `status`, `doctor`, `pull`, `configure`, `build`, `test`/`tests`, `full`, `run "path-to-model.gguf"`, `client`, `coverage`.

`full` is configure + build + tests, **without automatic pulling**. `pull` only runs `git pull --ff-only` after rejecting a dirty working tree. No commands delete or clean existing build directories, modify branches, push, elevate privilege, or install a service. `coverage` deliberately exits nonzero until real coverage support is implemented; `tests` deliberately exits nonzero for zero registered CTests.

Environment overrides: `NANSH_ROOT` (absolute checkout path), `NANSH_CONFIG=Debug|Release`, `NANSH_CUDA=OFF|ON`, `NANSH_BUILD`, `NANSH_LOG_DIR`, `NANSH_MODEL` and `NANSH_JOBS` (positive integer; trusted operator input). Default builds are under `out\win-x64-Debug` or `out\win-x64-Release`, **not** the tracked legacy Linux `build\` directory. Test discovery and output logs go to `%USERPROFILE%\Desktop\SalixNanshe` if Desktop exists, otherwise `out\logs`.

The preparer resolves the checkout from, in order: explicit `NANSH_ROOT`, repository-relative location when run in-place, current Git checkout, or the **unverified conventional** ERIDU location `%USERPROFILE%\repos\CPP\salix_nanshe`. It fails rather than guessing another repository. Use `call` for the preparer if environment variables must persist in the current CMD session.

## Optional `C:\Tools\scripts` installation

From the checkout, run:

```bat
call scripts\windows\install-eridu-tooling.bat
call C:\Tools\scripts\prepare-nansh.bat
call C:\Tools\scripts\nansh.bat status
```

The installer checks `C:\Tools\scripts` already exists, refuses any **different** existing launchers, copies only the two launchers, then byte-compares both with `fc /b`. It will not update differing installed scripts silently. Run the in-repository tools directly to test newer revisions, and deliberately reconcile copied scripts during a later maintenance step.

## Validation status

The scripts have been statically inspected only; **no Windows CMD execution, CMake Windows build or CTest run** was performed by the author. Current Windows configure/build failure and zero Nanshe tests are outstanding application port checkpoints, not launcher validation successes.

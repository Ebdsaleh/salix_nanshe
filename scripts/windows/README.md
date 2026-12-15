# Salix Nanshe — ERIDU Windows CMD tooling

These source-controlled launchers establish the familiar Salix-style ERIDU workflow. Native ERIDU evidence at `f1085a0` confirms portable core configure/build and 8/8 CTests passed. The current test branch now contains 26 registered Windows CTests; the 18 newly added framing and named-pipe tests are pending their own native gate. Nanshe is **not yet a Windows inference daemon**.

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

`full` is configure + build + tests, **without automatic pulling**. Until the Windows daemon exists, `configure` explicitly uses `-DNANSHE_BUILD_RUNTIME=OFF -DBUILD_TESTING=ON`; it builds `nanshe_core`, a Windows-only named-pipe library, and **26 registered CTests (8 original core + 12 frame + 6 Windows mock integration)**, **not** a running chatbot or model-inference binary. `pull` only runs `git pull --ff-only` after rejecting a dirty working tree. No commands delete or clean existing build directories, modify branches, push, elevate privilege, or install a service. `coverage` deliberately exits nonzero until real coverage support is implemented; `tests` deliberately exits nonzero for zero registered CTests. `doctor` uses `cl /?` with standard input closed and prints an explicit completion marker; it does not compile a project or invoke `cl /Bv` without source files.

Environment overrides: `NANSHE_ROOT` (absolute checkout path), `NANSHE_CONFIG=Debug|Release`, `NANSHE_CUDA=OFF|ON`, `NANSHE_BUILD`, `NANSHE_LOG_DIR`, `NANSHE_MODEL` and `NANSHE_JOBS` (positive integer; trusted operator input). Default builds are under `out\win-x64-Debug` or `out\win-x64-Release`, **not** the tracked legacy Linux `build\` directory. Test discovery and output logs go to `%USERPROFILE%\Desktop\SalixNanshe` if Desktop exists, otherwise `out\logs`.

The preparer canonicalizes both its discovered path and Git's reported checkout root through `pushd`/`%CD%`, so `C:/...` and `C:\...` compare correctly. The preparer resolves the checkout from, in order: explicit `NANSHE_ROOT`, repository-relative location when run in-place, current Git checkout, or the **unverified conventional** ERIDU location `%USERPROFILE%\repos\CPP\salix_nanshe`. It fails rather than guessing another repository. Use `call` for the preparer if environment variables must persist in the current CMD session.

## Optional `C:\Tools\scripts` installation

From the checkout, run:

```bat
call scripts\windows\install-eridu-tooling.bat
call C:\Tools\scripts\prepare-nanshe.bat
call C:\Tools\scripts\nanshe.bat status
```

The installer checks `C:\Tools\scripts` already exists, refuses any **different** existing launchers, copies only the two canonical launchers, then byte-compares both with `fc /b`. It will not update differing installed scripts silently. Run the in-repository tools directly to test newer revisions, and deliberately reconcile copied scripts during a later maintenance step.

## Validation status

Owner-supplied ERIDU VS2022 x64 Developer CMD evidence at `e5445bd` confirms that `prepare-nanshe.bat`, `doctor`, and `status` completed successfully with a clean `test` checkout. Owner-supplied ERIDU VS2022 x64 Developer CMD evidence at `f1085a0` confirms native Windows CMake configure, MSVC build and 8/8 core CTests GREEN. The 12 newly committed frame contracts PASSED 12/12 with GCC 14.2 on Linux using an exact-Git-blob-matching staging of the three frame-source files; this is *not* MSVC evidence. The six Windows named-pipe integration CTests have not yet run on ERIDU. Current 26/26 native acceptance is **PENDING**, not GREEN.

The canonical environment variables now use `NANSHE_` (for example `NANSHE_ROOT`). The preparer accepts the earlier `NANSH_` variables as fallback inputs; the new runner exclusively uses canonical names.

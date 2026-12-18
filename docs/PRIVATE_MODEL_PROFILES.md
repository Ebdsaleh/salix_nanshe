# Nanshe — private Granite and Qwen 4 GGUF settings (source candidate)

**Status:** source implementation on Nanshe `test`; native Windows validation pending.
The original exact-SHA CUDA and CPU GREEN baseline remains
`abb3f00a52c98912139c2bbc17aba5274f028779`. New DataPacket and
profile-tooling commits do not inherit its native acceptance.

## Once per Windows account, without copying model paths into Git

Nanshe now keeps TWO independent settings in the same existing private
`%LOCALAPPDATA%\SalixNanshe` directory:

- `granite_model.txt` — Granite GGUF only.
- `qwen4_model.txt` — Qwen-family GGUF used by the selected Qwen4 profile.

Existing `active_model.txt` and the old `set-model` command are **unchanged**.
The new settings are UTF-8/LF, written by atomic replacement and read
back after saving. Never add these files or raw model paths to Git.

In a trusted VS2022 x64 Developer CMD from the existing Nanshe checkout,
an operator with **both** Granite and Qwen profiles saved in VCCC may
explicitly import them with no path retyping:

```bat
call scripts\windows\nanshe.bat import-vccc-models
call scripts\windows\nanshe.bat models-status
call scripts\windows\nanshe.bat models-preflight
```

The import reads `%LOCALAPPDATA%\VirtualCompanyCommandCentre\settings.vccc`
**only on direct operator request**, using the documented VCCC5–VCCC9
saved-profile records (Granite first, Qwen second). It does not write
to or alter VCCC. It requires both saved profiles and validates both
real files, GGUF headers and architecture metadata before writing.
It refuses mismatched existing Nanshe settings instead of quietly
overwriting either. Save model settings in VCCC before importing.
A future VCCC persistence revision may require updating this importer.

To save or update each model independently, use `set-granite` or
`set-qwen4` followed by the **real file path selected by the
operator**. Commands reject absent, stale, directory, malformed,
symlinked, wrong-profile and example-placeholder inputs.
Each selected file must have a supported GGUF version 2/3 header,
a nonzero tensor count and a bounded readable `general.architecture`
value (`granite` for Granite, `qwen*` for the Qwen profile).
This is a *metadata preflight*, **not** a model-load or malware guarantee.

An explicit legacy compatibility import is also possible:
`import-legacy-granite` or `import-legacy-qwen4` reads the already
existing `active_model.txt` without modifying it and refuses a
family mismatch. It never guesses which family the legacy active
model represents.

## Resolution order

Each profile resolves independently in this order:

1. Four explicit positional `model-cuda-accept` arguments (both real
   files, explicit Nanshe root, GPU layers), when all are given.
2. Intentional environment overrides `NANSHE_GRANITE_MODEL` and
   `NANSHE_QWEN4_MODEL` on a per-profile basis.
3. Saved `granite_model.txt` / `qwen4_model.txt`.

A malformed or stale higher-priority setting **fails closed**; it never
silently falls back to another profile. The old `NANSHE_MODEL` remains
reserved for the existing `active_model` commands; it does not
automatically replace Granite or Qwen, which would risk a model mix-up.

The source root defaults to the current prepared Nanshe checkout,
and GPU layers default to **12** for the positive-offload acceptance
(provided `NANSHE_GPU_LAYERS` is not intentionally set). A four-argument
invocation overrides these defaults. A zero-layer control is executed
separately; setting the requested acceptance layers to zero is refused.

The `models-status` command validates both files but does not build
or load them. The `models-preflight` command additionally verifies
source-tree identity, GPU layer bounds and the existing privately
configured CUDA toolkit's nvcc version. The batch runner creates the
immutable evidence run-ID **before** preflight when acceptance is requested,
so a RED still produces recoverable logs and SHA-256 sidecars.

## One-command acceptance from a fresh x64 Developer CMD

**After both private settings are valid**, and from the existing
Nanshe checkout (no model paths typed again):

```bat
call scripts\windows\nanshe.bat model-cuda-accept
```

The command first checks both stored/overridden GGUF files and their
architecture metadata, the configured CUDA toolkit, source root and
positive GPU layer count. Only after preflight passes does it invoke
the existing separate `model-cuda-full` and `model-full` commands,
their dynamically registered CTests (including the DataPacket
Windows/AMSI contract), then the real Granite, Qwen4 and zero-offload
NSH1 probes. Original CTest discovery and execution logs, model stdout
and stderr, results and run-ID checksums retain the pre-existing
immutable evidence packaging.

**No acceptance command contains model path placeholders.** Do not claim
a new CPU/CUDA native GREEN merely because preflight or synthetic Python
tests pass. Windows-native validation must come from the owner's ERIDU
logs at the exact new source revision.

### Security limitations

GGUF metadata is attacker-controlled and may misidentify a model;
this parser bounds header reads but cannot validate a whole GGUF.
The VCCC import uses the documented private plaintext settings format
and is version-specific. It does not search the user's filesystem.
Model paths are not printed by the new status/preflight tools.
The existing native model backend can still emit diagnostic file paths
in the **private** evidence archive; do not post such archives publicly.
No driver changes, model downloads, model execution, network scanning,
PR merge, shell privileges or independent audit are granted here.

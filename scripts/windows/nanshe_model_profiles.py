"""Salix Nanshe private per-user Granite/Qwen GGUF profiles and CUDA gate.

No model paths are stored in Git, exposed on stdout, downloaded, or scanned
from arbitrary directories. Commands only read selected files. VCCC settings
import is explicitly requested and never modifies VCCC's private settings.
"""
from __future__ import annotations

import argparse
import io
import os
from pathlib import Path
import re
import shlex
import stat
import struct
import subprocess
import sys
import tempfile
from typing import Mapping

from nanshe_cuda_root import compiler_version, selected_root, setting_file

PROFILES = ("granite", "qwen4")
ENV_KEYS = {"granite": "NANSHE_GRANITE_MODEL", "qwen4": "NANSHE_QWEN4_MODEL"}
FILENAMES = {"granite": "granite_model.txt", "qwen4": "qwen4_model.txt"}
MAX_PROFILE_FILE = 8192
MAX_GGUF_METADATA = 2 * 1024 * 1024
MAX_GGUF_FIELDS = 8192
MAX_MODEL_BYTES = (1 << 63) - 1
REJECTED_EXAMPLES = ("FULL_GRANITE_GGUF_PATH", "FULL_QWEN_GGUF_PATH", "MODEL.GGUF", "MODEL_PATH")


class ConfigurationError(Exception):
    """Actionable, non-path-disclosing private configuration error."""


class NativeGateFailure(ConfigurationError):
    """The requested native gate actually ran and returned nonzero."""


def model_dir(env: Mapping[str, str]) -> Path:
    value = env.get("LOCALAPPDATA")
    if not value:
        raise ConfigurationError("LOCALAPPDATA is missing; cannot use private model settings")
    parent = Path(value)
    if not parent.is_absolute() or not parent.is_dir():
        raise ConfigurationError("LOCALAPPDATA is not an existing absolute directory")
    return parent / "SalixNanshe"


def setting(profile: str, env: Mapping[str, str]) -> Path:
    if profile not in PROFILES:
        raise ConfigurationError("unknown model profile")
    return model_dir(env) / FILENAMES[profile]


def _valid_path(raw: str, profile: str) -> Path:
    if not raw or raw.strip() != raw or len(raw) > 4096 or any(x in raw for x in '\0\n\r"'):
        raise ConfigurationError(f"{profile}: empty, malformed, or noncanonical model path")
    if any(example == raw.upper() for example in REJECTED_EXAMPLES) or "GGUF_PATH" in raw.upper():
        raise ConfigurationError(f"{profile}: literal example placeholder is not a real model file")
    path = Path(raw)
    if not path.is_absolute():
        raise ConfigurationError(f"{profile}: a full absolute GGUF file path is required")
    if os.name == "nt" and path.drive.startswith('\\\\'):
        raise ConfigurationError(f"{profile}: remote/UNC GGUF paths are not permitted")
    try:
        if not path.is_file() or path.is_symlink() or path.suffix.lower() != ".gguf":
            raise ConfigurationError(f"{profile}: regular existing .gguf file required (not a directory or symlink)")
        source_stat = path.stat()
        reparse = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)
        if getattr(source_stat, "st_file_attributes", 0) & reparse:
            raise ConfigurationError(f"{profile}: reparse-point model files are not supported")
        if not stat.S_ISREG(source_stat.st_mode) or source_stat.st_size < 24 or source_stat.st_size > MAX_MODEL_BYTES:
            raise ConfigurationError(f"{profile}: unreadable, empty or nonregular GGUF file")
        return path.resolve(strict=True)
    except ConfigurationError:
        raise
    except (OSError, RuntimeError, ValueError) as exc:
        raise ConfigurationError(f"{profile}: cannot read or canonicalize existing GGUF file") from exc


def _gguf_architecture(path: Path, profile: str) -> str:
    """Read only bounded GGUF metadata; never load tensors or infer model quality."""
    try:
        with path.open("rb") as f:
            scanned = 0

            def read_exact(length: int) -> bytes:
                nonlocal scanned
                if length < 0 or length > MAX_GGUF_METADATA - scanned:
                    raise ConfigurationError(f"{profile}: oversized GGUF metadata")
                result = f.read(length)
                if len(result) != length:
                    raise ConfigurationError(f"{profile}: truncated/unreadable GGUF header")
                scanned += length
                return result

            def uint32() -> int:
                return struct.unpack("<I", read_exact(4))[0]

            def uint64() -> int:
                return struct.unpack("<Q", read_exact(8))[0]

            def text(max_size: int) -> str:
                length = uint64()
                if length > max_size:
                    raise ConfigurationError(f"{profile}: GGUF metadata field too long")
                return read_exact(length).decode("utf-8", errors="strict")

            if read_exact(4) != b"GGUF":
                raise ConfigurationError(f"{profile}: file does not have a GGUF magic header")
            version = uint32()
            if version not in (2, 3):
                raise ConfigurationError(f"{profile}: unsupported GGUF header version {version}")
            tensor_count = uint64()
            kv_count = uint64()
            if not tensor_count or kv_count == 0 or kv_count > MAX_GGUF_FIELDS:
                raise ConfigurationError(f"{profile}: invalid GGUF tensor/metadata count")

            def skip_value(value_type: int, depth: int = 0) -> None:
                if depth > 1:
                    raise ConfigurationError(f"{profile}: nested GGUF arrays are not supported")
                scalar_sizes = {0: 1, 1: 1, 2: 2, 3: 2, 4: 4, 5: 4,
                                6: 4, 7: 1, 10: 8, 11: 8, 12: 8}
                if value_type in scalar_sizes:
                    read_exact(scalar_sizes[value_type])
                elif value_type == 8:
                    text(MAX_GGUF_METADATA)
                elif value_type == 9:
                    member_type, items = uint32(), uint64()
                    if items > 262144:
                        raise ConfigurationError(f"{profile}: oversized GGUF array")
                    for _ in range(items):
                        skip_value(member_type, depth + 1)
                else:
                    raise ConfigurationError(f"{profile}: unsupported GGUF metadata field type")

            for _ in range(kv_count):
                key = text(256)
                value_type = uint32()
                if key == "general.architecture":
                    if value_type != 8:
                        raise ConfigurationError(f"{profile}: invalid GGUF architecture metadata type")
                    architecture = text(128).lower()
                    if not architecture or not re.fullmatch("[a-z0-9_-]{2,64}", architecture):
                        raise ConfigurationError(f"{profile}: malformed GGUF architecture metadata")
                    return architecture
                skip_value(value_type)
            raise ConfigurationError(f"{profile}: general.architecture not found in bounded GGUF metadata")
    except ConfigurationError:
        raise
    except (OSError, UnicodeError, ValueError, struct.error) as exc:
        raise ConfigurationError(f"{profile}: cannot parse readable GGUF metadata") from exc


def verify_model(profile: str, raw: str) -> Path:
    path = _valid_path(raw, profile)
    architecture = _gguf_architecture(path, profile)
    if (profile == "granite" and architecture != "granite") or (
        profile == "qwen4" and not architecture.startswith("qwen")
    ):
        raise ConfigurationError(f"{profile}: model-family mismatch (GGUF architecture={architecture})")
    return path


def _saved_text(path: Path, profile: str) -> str:
    try:
        value = path.read_bytes()
        if len(value) > MAX_PROFILE_FILE or not value or b"\0" in value:
            raise ConfigurationError(f"{profile}: private saved configuration is malformed")
        if value.endswith(b"\n"):
            value = value[:-1]
        if b"\n" in value or b"\r" in value:
            raise ConfigurationError(f"{profile}: private saved configuration has extra lines")
        return value.decode("utf-8", "strict")
    except ConfigurationError:
        raise
    except (OSError, UnicodeError) as exc:
        raise ConfigurationError(f"{profile}: unable to read private model setting") from exc


def resolve(profile: str, explicit: str | None, env: Mapping[str, str]) -> tuple[Path, str]:
    if explicit is not None:
        return verify_model(profile, explicit), "command line"
    key = ENV_KEYS[profile]
    if key in env:
        # Intentionally set invalid overrides fail CLOSED; do not fall back.
        return verify_model(profile, env[key]), key
    saved = setting(profile, env)
    if not saved.is_file():
        raise ConfigurationError(f"{profile}: model not configured. Use set-{profile} or explicit import-vccc/import-legacy")
    return verify_model(profile, _saved_text(saved, profile)), "per-user setting"


def _atomic_write(path: Path, value: str) -> None:
    encoded = (value + "\n").encode("utf-8")
    if len(encoded) > MAX_PROFILE_FILE:
        raise ConfigurationError("canonical private GGUF path is too long")
    tmp = None
    try:
        path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".model-", suffix=".tmp", delete=False) as f:
            tmp = Path(f.name)
            f.write(encoded)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
        if path.read_bytes() != encoded:
            raise ConfigurationError("private model setting readback mismatch")
    except ConfigurationError:
        raise
    except OSError as exc:
        raise ConfigurationError("unable to atomically persist private model setting") from exc
    finally:
        if tmp is not None:
            tmp.unlink(missing_ok=True)


def save_one(profile: str, raw: str, env: Mapping[str, str]) -> None:
    valid = verify_model(profile, raw)
    _atomic_write(setting(profile, env), str(valid))
    result, origin = resolve(profile, None, {k: v for k, v in env.items() if k != ENV_KEYS[profile]})
    if result != valid or origin != "per-user setting":
        raise ConfigurationError(f"{profile}: private model verification failed after update")


def _parse_vccc_profiles(source: Path) -> tuple[str, str]:
    try:
        st = source.stat()
        if not source.is_file() or source.is_symlink() or st.st_size > 8 * 1024 * 1024:
            raise ConfigurationError("VCCC settings unavailable or too large")
        text = source.read_bytes().decode("utf-8", "strict")
        if (st.st_size != source.stat().st_size or st.st_mtime_ns != source.stat().st_mtime_ns):
            raise ConfigurationError("VCCC settings changed during import; retry after saving profiles")
        lexer = shlex.shlex(io.StringIO(text), posix=True)
        lexer.whitespace_split = True
        lexer.commenters = ""
        it = iter(lexer)

        def token() -> str:
            try:
                return next(it)
            except StopIteration as exc:
                raise ConfigurationError("VCCC saved profile record is incomplete") from exc

        def bounded_count(limit: int) -> int:
            word = token()
            if not word.isascii() or not word.isdecimal() or len(word) > 8:
                raise ConfigurationError("VCCC settings record contains an invalid count")
            value = int(word)
            if value > limit:
                raise ConfigurationError("VCCC settings contains too many saved records")
            return value

        magic = token()
        if magic not in {"VCCC5", "VCCC6", "VCCC7", "VCCC8", "VCCC9"}:
            raise ConfigurationError("VCCC settings schema is not one of the supported saved-profile versions")
        # VCCC5+: remember, notifications, tray, pipe, browser mode/path,
        # language/theme, active messages, inactive sessions, active model.
        for _ in range(4):
            if bounded_count(1) not in (0, 1):
                raise ConfigurationError("invalid VCCC settings flag")
        for _ in range(4):
            token()  # browser mode/path, UI language/theme
        active_count = bounded_count(4096)
        for _ in range(active_count * 4):
            token()  # role/mock/id/quoted text
        for _ in range(2):
            token()  # active-session ID and title
        bounded_count(2**31 - 1)  # session sequence number
        inactive = bounded_count(256)
        for _ in range(inactive):
            token(); token()  # session ID/title
            n = bounded_count(4096)
            for _ in range(n * 4):
                token()
        bounded_count(1)  # active model selection, not a profile name
        paths: list[str] = []
        for _ in PROFILES:  # VCCC source defines order: Granite, Qwen4.
            backend = token()
            token()  # Nanshe executable path
            model_path = token()
            readonly = bounded_count(1)
            token()  # allowed source root
            if backend not in ("cpu", "cuda"):
                raise ConfigurationError("VCCC profile is disabled or uses an unsupported inference backend")
            paths.append(model_path)
        return paths[0], paths[1]
    except ConfigurationError:
        raise
    except (OSError, UnicodeError, ValueError) as exc:
        raise ConfigurationError("cannot safely read or parse read-only VCCC settings") from exc


def import_vccc(env: Mapping[str, str]) -> None:
    # Explicit command is the sole authority for importing; never scan dirs.
    source = model_dir(env).parent / "VirtualCompanyCommandCentre" / "settings.vccc"
    granite, qwen4 = _parse_vccc_profiles(source)
    if not granite or not qwen4:
        raise ConfigurationError("VCCC must have both Granite and Qwen model profiles saved before import")
    g = verify_model("granite", granite)
    q = verify_model("qwen4", qwen4)
    if g == q:
        raise ConfigurationError("VCCC Granite and Qwen profiles resolve to the same model file")
    # Two validated profiles. Keep the legacy active_model.txt unchanged.
    # Fail closed on existing incompatible profiles instead of overwriting.
    destinations = {p: setting(p, env) for p in PROFILES}
    for profile, path in (("granite", g), ("qwen4", q)):
        saved = destinations[profile]
        if saved.exists() and _saved_text(saved, profile) != str(path):
            raise ConfigurationError(f"{profile}: existing saved setting differs; use set-{profile} explicitly to replace")
    newly_written: list[Path] = []
    try:
        for profile, path in (("granite", g), ("qwen4", q)):
            if not destinations[profile].exists():
                _atomic_write(destinations[profile], str(path))
                newly_written.append(destinations[profile])
    except ConfigurationError:
        for created in newly_written:
            try:
                created.unlink()
            except OSError:
                raise ConfigurationError("VCCC import interrupted; manual review of private model settings required")
        raise
    for profile, expected_path in (("granite", g), ("qwen4", q)):
        actual, _ = resolve(profile, None, {k: v for k, v in env.items() if k != ENV_KEYS[profile]})
        if actual != expected_path:
            raise ConfigurationError(f"{profile}: failed readback after VCCC import")


def import_legacy(profile: str, env: Mapping[str, str]) -> None:
    # Legacy set-model file is never modified. Import requires explicit command.
    legacy = model_dir(env) / "active_model.txt"
    if not legacy.is_file():
        raise ConfigurationError("legacy active_model.txt is unavailable; configure the selected model explicitly")
    try:
        raw = legacy.read_bytes()
        if not raw or len(raw) > MAX_PROFILE_FILE or b"\0" in raw:
            raise ConfigurationError("legacy active model setting is invalid")
        raw_path = raw.decode("utf-8", "strict").strip("\n")
    except (UnicodeError, OSError) as exc:
        raise ConfigurationError("legacy active model encoding is unavailable; use set-granite/set-qwen4") from exc
    if "\n" in raw_path or "\r" in raw_path:
        raise ConfigurationError("legacy active model contains unexpected lines")
    save_one(profile, raw_path, env)


def status(env: Mapping[str, str]) -> int:
    success = True
    for profile in PROFILES:
        try:
            _, origin = resolve(profile, None, env)
            print(f"[NANSHE] {profile}: VALID GGUF header/profile, source={origin} (path withheld)")
        except ConfigurationError as exc:
            success = False
            print(f"[NANSHE] {profile}: RED {exc}", file=sys.stderr)
    return 0 if success else 2


def source_root(raw: str) -> Path:
    if not raw or len(raw) > 4096:
        raise ConfigurationError("source root is missing or malformed")
    try:
        root = Path(raw)
        if not root.is_absolute() or not root.is_dir() or root.is_symlink():
            raise ConfigurationError("source root must be an existing absolute Nanshe directory")
        if not (root / "CMakeLists.txt").is_file() or not (
            root / "src" / "core" / "InferenceWorker.cpp"
        ).is_file() or not (root / "scripts" / "windows" / "nanshe.bat").is_file():
            raise ConfigurationError("source root is missing Nanshe source or runner files")
        return root.resolve(strict=True)
    except ConfigurationError:
        raise
    except (OSError, RuntimeError, ValueError) as exc:
        raise ConfigurationError("source root could not be canonicalized") from exc


def layer_count(raw: str) -> int:
    if not raw or not raw.isascii() or not raw.isdecimal() or len(raw) > 3:
        raise ConfigurationError("GPU layers must be a decimal integer from 1 through 128")
    value = int(raw)
    if not 1 <= value <= 128:
        raise ConfigurationError("GPU acceptance requires 1..128 GPU layers (zero-layer CPU control runs automatically)")
    return value


def preflight(explicit_granite: str | None, explicit_qwen4: str | None,
              explicit_root: str | None, explicit_layers: str | None,
              env: Mapping[str, str]) -> tuple[Path, Path, Path, int]:
    g, gs = resolve("granite", explicit_granite, env)
    q, qs = resolve("qwen4", explicit_qwen4, env)
    if g == q:
        raise ConfigurationError("Granite and Qwen paths refer to the same file")
    root = source_root(explicit_root if explicit_root is not None else env.get("NANSHE_ROOT", ""))
    configured_root = env.get("NANSHE_ROOT")
    if configured_root and os.path.normcase(str(root)) != os.path.normcase(str(source_root(configured_root))):
        raise ConfigurationError("source root differs from the configured Nanshe checkout")
    layers = layer_count(explicit_layers if explicit_layers is not None else env.get("NANSHE_GPU_LAYERS", "12"))
    cuda = selected_root(dict(env), setting_file(dict(env)))
    if not cuda:
        raise ConfigurationError("CUDA toolkit unavailable; use set-cuda-root or cuda-doctor before acceptance")
    version = compiler_version(cuda[1])
    if version is None:
        raise ConfigurationError("CUDA toolkit nvcc version check failed")
    print(f"[NANSHE] Granite: valid saved/selected GGUF, source={gs}; Qwen4: valid, source={qs}", flush=True)
    print(f"[NANSHE] source root: valid; CUDA toolkit: {version[0]}.{version[1]}; requested layers: {layers}", flush=True)
    return g, q, root, layers


def _run_batch(runner: Path, action: str, root: Path) -> None:
    # Model paths never pass through cmd.exe. All batch invocations use only a
    # trusted checked source runner and a fixed action token.
    # Windows cmd /s /c may strip the inner quotes from a quoted BAT
    # invocation may present the path's surrounding quotes as literal characters.
    # Supply CALL and the checked script path as separate argv components;
    # Python quotes spaced/Unicode paths via Windows list2cmdline. No GGUF
    # paths or other untrusted content enter the command interpreter.
    if action not in ("model-cuda-full", "model-full"):
        raise ConfigurationError("unsupported native build action")
    if any(ch in str(runner) for ch in '"%&|<>^!\r\n'):
        raise ConfigurationError("checkout path contains unsafe CMD metacharacters")
    try:
        code = subprocess.run(["cmd.exe", "/d", "/c", "call", str(runner), action],
                              cwd=str(root), check=False).returncode
    except OSError as exc:
        raise ConfigurationError("Windows CMD launcher unavailable for native build") from exc
    if code:
        raise NativeGateFailure(f"{action}: native build or CTest failed, exit_code={code}; review retained evidence")


def cuda_runtime_env(env: Mapping[str, str]) -> dict[str, str]:
    """Scoped CUDA DLL search path for launched model children, not OS PATH."""
    selected = selected_root(dict(env), setting_file(dict(env)))
    if not selected:
        raise ConfigurationError("configured CUDA toolkit unavailable for native model subprocess")
    runtime_dir = selected[1] / "bin"
    if not (runtime_dir / "cudart64_12.dll").is_file():
        raise ConfigurationError("configured CUDA toolkit lacks bin/cudart64_12.dll")
    child_env = dict(env)
    existing = child_env.get("PATH", "")
    child_env["PATH"] = str(runtime_dir) + (os.pathsep + existing if existing else "")
    return child_env


def run_accept(g: Path, q: Path, root: Path, layers: int, env: Mapping[str, str]) -> None:
    evidence_path = env.get("NANSHE_EVIDENCE_DIR")
    if not evidence_path:
        raise ConfigurationError("evidence run directory missing; invoke model-cuda-accept through nanshe.bat")
    evidence = Path(evidence_path)
    if not evidence.is_absolute() or not evidence.is_dir():
        raise ConfigurationError("evidence directory is not an existing run directory")
    runner = root / "scripts" / "windows" / "nanshe.bat"
    # No successful native CUDA claim from a single preflight/status command.
    _run_batch(runner, "model-cuda-full", root)
    _run_batch(runner, "model-full", root)
    smoke_env = cuda_runtime_env(env)
    config = env.get("NANSHE_CONFIG", "Debug")
    if config not in {"Debug", "Release"}:
        raise ConfigurationError("NANSHE_CONFIG must be Debug or Release")
    cuda_build = Path(env.get("NANSHE_CUDA_MODEL_BUILD", str(root / "out" / f"win-x64-{config}-llama-cuda")))
    server, client = cuda_build / "nanshe-model-pipe.exe", cuda_build / "nanshe-model-acceptance-client.exe"
    if not server.is_file() or not client.is_file():
        raise ConfigurationError("CUDA model-pipe or acceptance-client executable missing after build")
    smoke = root / "scripts" / "windows" / "nanshe_cuda_smoke.py"
    tasks = (("granite", g, layers, "cuda-granite"),
             ("qwen4", q, layers, "cuda-qwen4"),
             ("granite", g, 0, "cuda-cpu-fallback"))
    for profile, model, n, folder in tasks:
        output = evidence / folder
        output.mkdir(exist_ok=False)
        command = [sys.executable, str(smoke), str(server), str(client), profile,
                   str(model), str(root), str(n), str(output)]
        try:
            code = subprocess.run(command, check=False, cwd=str(root), env=smoke_env).returncode
        except OSError as exc:
            raise ConfigurationError("model NSH1 smoke launcher unavailable") from exc
        if code:
            raise NativeGateFailure(f"{profile}: model-backed {n}-layer NSH1 probe failed, exit_code={code}; review evidence")
    print("[NANSHE] PASS: CUDA/CPU CTests, Granite/Qwen GPU and zero-layer NSH1 acceptance", flush=True)


def main(argv: list[str] | None = None, env: Mapping[str, str] | None = None) -> int:
    argv = list(sys.argv[1:] if argv is None else argv)
    env = os.environ if env is None else env
    try:
        if argv[:1] == ["set"] and len(argv) == 3 and argv[1] in PROFILES:
            save_one(argv[1], argv[2], env)
            print(f"[NANSHE] {argv[1]} model saved and verified in private Local AppData (path withheld)")
            return 0
        if argv == ["status"]:
            return status(env)
        if argv == ["import-vccc"]:
            import_vccc(env)
            print("[NANSHE] Granite and Qwen4 imported read-only from VCCC settings; both validated")
            return 0
        if len(argv) == 2 and argv[0] == "import-legacy" and argv[1] in PROFILES:
            import_legacy(argv[1], env)
            print(f"[NANSHE] {argv[1]} imported from legacy active_model.txt; original untouched")
            return 0
        if argv[:1] in (["preflight"], ["accept"]):
            parser = argparse.ArgumentParser(prog="nanshe_model_profiles.py " + argv[0])
            parser.add_argument("--granite")
            parser.add_argument("--qwen4")
            parser.add_argument("--root")
            parser.add_argument("--layers")
            a = parser.parse_args(argv[1:])
            values = preflight(a.granite, a.qwen4, a.root, a.layers, env)
            if argv[0] == "accept":
                run_accept(*values, env)
            else:
                print("[NANSHE] PASS: both GGUFs, Nanshe source root, layer selection and CUDA toolkit ready", flush=True)
            return 0
        print("Usage: set granite|qwen4 FULL_GGUF | status | import-vccc | import-legacy granite|qwen4 | preflight [--granite FILE --qwen4 FILE --root ROOT --layers 1..128] | accept [same options]", file=sys.stderr)
        return 2
    except NativeGateFailure as exc:
        print(f"[NANSHE] RED: {exc}", file=sys.stderr)
        return 1
    except ConfigurationError as exc:
        print(f"[NANSHE] RED: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())

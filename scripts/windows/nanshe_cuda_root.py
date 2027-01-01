"""Private, explicit CUDA toolkit selection for Nanshe (never change global PATH).

Only --resolve writes a canonical root to stdout for CMD for/f capture.
No network requests, driver changes, registry edits or CUDA installation.
"""
from __future__ import annotations
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

VERSION = re.compile(r"\brelease\s+(\d+)\.(\d+)\b", re.I)
INVALID_CMD = set('\r\n\0"!%&|<>^')

def valid_root(raw: str) -> Path | None:
    if not raw or len(raw) > 4096 or any(c in INVALID_CMD for c in raw):
        return None
    try:
        value = Path(raw)
        if not value.is_absolute() or not value.is_dir() or value.is_symlink():
            return None
        root = value.resolve(strict=True)
        compiler = root / "bin" / "nvcc.exe"
        if not compiler.is_file() or compiler.is_symlink():
            return None
        return root
    except (OSError, RuntimeError, ValueError):
        return None

def parse_version(output: str) -> tuple[int, int] | None:
    match = VERSION.search(output)
    if not match:
        return None
    major, minor = (int(value) for value in match.groups())
    if not (12 <= major <= 13 and 0 <= minor <= 99):
        return None
    return major, minor

def compiler_version(root: Path) -> tuple[int, int] | None:
    try:
        output = subprocess.run(
            [str(root / "bin" / "nvcc.exe"), "--version"],
            capture_output=True, text=True, timeout=15, check=False)
    except (OSError, subprocess.TimeoutExpired):
        return None
    if output.returncode:
        return None
    return parse_version(output.stdout + "\n" + output.stderr)

def setting_file(environ: dict[str, str]) -> Path | None:
    parent = environ.get("LOCALAPPDATA", "")
    if not parent:
        return None
    folder = Path(parent)
    return folder / "SalixNanshe" / "cuda_root.txt" if folder.is_absolute() else None

def selected_root(environ: dict[str, str], saved: Path | None) -> tuple[str, Path] | None:
    # An explicitly set but invalid override fails CLOSED, never falls through.
    override = environ.get("NANSHE_CUDA_ROOT")
    if override is not None:
        root = valid_root(override)
        return ("NANSHE_CUDA_ROOT override", root) if root else None
    if saved and saved.is_file():
        try:
            value = saved.read_text(encoding="utf-8")
            root = valid_root(value.removesuffix("\n"))
            return ("per-user setting", root) if root and "\n" not in value.removesuffix("\n") else None
        except (OSError, UnicodeError):
            return None
    for key in ("CUDA_PATH", "CUDA_HOME", "CUDA_ROOT"):
        candidate = environ.get(key, "")
        if candidate:
            root = valid_root(candidate)
            if root:
                return (key, root)
    binary = shutil.which("nvcc.exe")
    if binary:
        root = valid_root(str(Path(binary).parent.parent))
        if root:
            return ("PATH discovery", root)
    return None

def store(root: Path, saved: Path) -> bool:
    # Atomic replacement, no newlines/ambiguous values and readback required.
    temporary = None
    try:
        saved.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(
            mode="w", encoding="utf-8", newline="\n",
            dir=saved.parent, prefix=".cuda-", suffix=".tmp",
            delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(str(root) + "\n")
        os.replace(temporary, saved)
        return saved.read_bytes() == (str(root) + "\n").encode("utf-8")
    except (OSError, UnicodeError):
        return False
    finally:
        if temporary and temporary.exists():
            temporary.unlink(missing_ok=True)

def self_test() -> int:
    with tempfile.TemporaryDirectory(prefix="nanshe_cuda_config_") as folder:
        base = Path(folder)
        cuda = base / "CUDA Toolkit"
        (cuda / "bin").mkdir(parents=True)
        (cuda / "bin" / "nvcc.exe").write_bytes(b"fixture -- NOT a CUDA compiler")
        saved = base / "appdata" / "SalixNanshe" / "cuda_root.txt"
        assert valid_root(str(cuda)) == cuda.resolve()
        assert valid_root("") is None
        assert valid_root(str(base / "missing")) is None
        assert valid_root(str(cuda) + "\n") is None
        assert valid_root(str(cuda) + "&echo") is None
        assert parse_version("Cuda compilation tools, release 12.9, V12.9.86") == (12, 9)
        assert parse_version("Cuda compilation tools, release 11.8") is None
        assert parse_version("release unknown") is None
        assert store(cuda.resolve(), saved)
        assert selected_root({}, saved) == ("per-user setting", cuda.resolve())
        assert selected_root({"NANSHE_CUDA_ROOT": str(cuda)}, saved) == (
            "NANSHE_CUDA_ROOT override", cuda.resolve())
        assert selected_root({"NANSHE_CUDA_ROOT": str(base / "invalid")}, saved) is None
        saved.write_text("bad\nmore\n", encoding="utf-8")
        assert selected_root({}, saved) is None
        saved.unlink()
        assert selected_root({"CUDA_PATH": str(cuda)}, saved) == ("CUDA_PATH", cuda.resolve())
    print("PASS: private CUDA path, precedence, atomic save/readback, invalid paths and version parser")
    return 0

def main(argv: list[str]) -> int:
    if argv == ["--self-test"]:
        return self_test()
    saved = setting_file(os.environ)
    if argv and argv[0] == "set" and len(argv) == 2:
        root = valid_root(argv[1])
        if not root or not saved:
            print("[NANSHE] RED: invalid toolkit root or LOCALAPPDATA unavailable", file=sys.stderr)
            return 2
        version = compiler_version(root)
        if not version:
            print("[NANSHE] RED: nvcc could not prove supported CUDA toolkit 12.x/13.x", file=sys.stderr)
            return 2
        if not store(root, saved):
            print("[NANSHE] RED: private CUDA setting did not persist", file=sys.stderr)
            return 3
        print(f"[NANSHE] PRIVATE CUDA toolkit configured ({version[0]}.{version[1]}); no global environment changes.")
        return 0
    if argv == ["resolve"] or argv == ["doctor"]:
        found = selected_root(os.environ, saved)
        if not found:
            print("[NANSHE] RED: no valid CUDA toolkit; check override, private setting or CUDA_PATH", file=sys.stderr)
            return 2
        source, root = found
        version = compiler_version(root)
        if not version:
            print("[NANSHE] RED: nvcc version check failed; CUDA build refused", file=sys.stderr)
            return 3
        if argv == ["resolve"]:
            print(str(root))  # Only stdout content: consumed by for /f in CMD.
        else:
            print(f"[NANSHE] CUDA source={source}; nvcc={version[0]}.{version[1]}; root={root}")
        return 0
    print("Usage: nanshe_cuda_root.py set ROOT | resolve | doctor | --self-test", file=sys.stderr)
    return 2

if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))

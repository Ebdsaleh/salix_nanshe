"""Foreground Nanshe NSH1 binary-pipe smoke; never starts a service.

Explicit human invocation only. Uses a separate stderr file so llama
metadata cannot corrupt framed stdout. A process watchdog kills the
child after timeout; it does NOT imply cooperative decode cancellation.
"""
from __future__ import annotations
import pathlib
import struct
import subprocess
import sys

_HEADER = struct.Struct("<4sHHI")
_MAX_REPLY = 65536
_PROMPTS = (
    "Hello Nanshe. Briefly introduce yourself.",
    "Remember that the temporary test word is cedar.",
    "What temporary test word did I give you?",
)

def _request(text: str) -> bytes:
    data = text.encode("utf-8")
    if not (1 <= len(data) <= 1024):
        raise ValueError("bounded prompt required")
    return _HEADER.pack(b"NSH1", 1, 1, len(data)) + data

def _responses(data: bytes) -> list[tuple[int, str]]:
    decoded = []
    index = 0
    for _ in _PROMPTS:
        if len(data) - index < _HEADER.size:
            raise ValueError("truncated NSH1 response header")
        magic, version, kind, size = _HEADER.unpack_from(data, index)
        index += _HEADER.size
        if magic != b"NSH1" or version != 1 or kind not in (2, 3):
            raise ValueError("invalid NSH1 response header")
        if size > _MAX_REPLY or len(data) - index < size:
            raise ValueError("invalid NSH1 response payload length")
        payload = data[index:index + size].decode("utf-8", errors="strict")
        index += size
        decoded.append((kind, payload))
    if index != len(data):
        raise ValueError("unexpected trailing NSH1 response data")
    return decoded

def main() -> int:
    if len(sys.argv) != 4:
        print("Usage: nanshe_model_stdio_probe.py EXECUTABLE GGUF STDERR_LOG",
              file=sys.stderr)
        return 2
    exe, model, diag = map(pathlib.Path, sys.argv[1:])
    if not exe.is_file() or not model.is_file():
        print("[Nanshe] Missing local executable or trusted GGUF.", file=sys.stderr)
        return 2
    if not diag.parent.is_dir() or diag.exists():
        print("[Nanshe] Diagnostic destination invalid/collision.", file=sys.stderr)
        return 2
    request = b"".join(_request(p) for p in _PROMPTS)
    request += _HEADER.pack(b"NSH1", 1, 1, 0)
    try:
        with diag.open("xb") as diagnostics:
            with subprocess.Popen([str(exe), str(model)],
                                  stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE,
                                  stderr=diagnostics,
                                  shell=False) as child:
                try:
                    raw, _ = child.communicate(input=request, timeout=180)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.communicate()
                    print("[Nanshe] RED: framed child exceeded watchdog; killed.",
                          file=sys.stderr)
                    return 5
                if child.returncode != 0:
                    print(f"[Nanshe] RED: framed child exited {child.returncode}.",
                          file=sys.stderr)
                    return 5
        responses = _responses(raw)
    except (OSError, ValueError, UnicodeError) as err:
        print(f"[Nanshe] RED: framed transport validation: {type(err).__name__}.",
              file=sys.stderr)
        return 5
    for number, (kind, response) in enumerate(responses, start=1):
        print(f"FRAME turn={number} type={'response' if kind==2 else 'error'} "
              f"body={response}")
    completed = sum(kind == 2 for kind, _ in responses)
    print(f"FRAME SUMMARY turns={len(_PROMPTS)} completed={completed} "
          f"errors={len(_PROMPTS)-completed}")
    return 0 if completed == len(_PROMPTS) else 5

if __name__ == "__main__":
    raise SystemExit(main())

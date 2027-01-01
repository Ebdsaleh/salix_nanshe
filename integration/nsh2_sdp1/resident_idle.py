"""Per-user resident idle preference. No model, shell or network access."""
import json
import os
from pathlib import Path
import re
import stat
import sys
import tempfile

VERSION = "nanshe.idle/2"
DEFAULT_SECONDS = 3600
MAX_SECONDS = 86400


def location():
    win = os.name == "nt"
    root = Path(os.environ.get("LOCALAPPDATA" if win else "HOME", ""))
    if not root.is_absolute() or (win and str(root).startswith("\\\\")):
        raise ValueError("local profile required")
    return (root if win else root / ".config") / "SalixNanshe" / "resident.idle"


def status():
    result = dict(contract=VERSION, enabled=False, seconds=DEFAULT_SECONDS, source="invalid")
    try:
        path = location()
        info = path.lstat()
        if not stat.S_ISREG(info.st_mode) or info.st_size >= 48:
            return result
        if os.name != "nt" and info.st_uid != os.geteuid():
            return result
        fd = os.open(path, os.O_RDONLY | getattr(os, "O_BINARY", 0) |
                     getattr(os, "O_NONBLOCK", 0) | getattr(os, "O_NOFOLLOW", 0))
        with os.fdopen(fd, "rb") as f:
            if not os.path.samestat(info, os.fstat(fd)):
                return result
            m = re.fullmatch(rb"nanshe\.idle/([12]) ([01]) ([1-9][0-9]{0,4})\n", f.read(48))
        if m and int(m[3]) <= (600 if m[1] == b"1" else MAX_SECONDS):
            result.update(enabled=m[2] == b"1", seconds=int(m[3]),
                          source="legacy" if m[1] == b"1" else "saved")
    except FileNotFoundError:
        result.update(source="default")
    except (ValueError, OSError):
        pass
    return result


def configure(words):
    if not words or words == ["status"]:
        return status()
    if len(words) > 2 or words[0] not in ("on", "off"):
        raise ValueError("expected on [seconds], off [seconds] or status")
    seconds = words[1] if len(words) == 2 else str(DEFAULT_SECONDS if words[0] == "on" else status()["seconds"])
    if not re.fullmatch(r"[1-9][0-9]{0,4}", seconds) or int(seconds) > MAX_SECONDS:
        raise ValueError("expected 1..86400 seconds")
    path = location()
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    enabled = words[0] == "on"
    fd, tmp = tempfile.mkstemp(dir=path.parent)
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(f"{VERSION} {int(enabled)} {seconds}\n".encode("ascii"))
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    finally:
        Path(tmp).unlink(missing_ok=True)
    result = status()
    if result != dict(contract=VERSION, enabled=enabled, seconds=int(seconds), source="saved"):
        raise OSError("idle readback mismatch")
    return result


if __name__ == "__main__":
    try:
        print(json.dumps(configure(sys.argv[1:])))
    except (ValueError, OSError) as error:
        sys.exit("idle setting refused: " + str(error))

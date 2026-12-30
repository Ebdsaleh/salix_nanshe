"""Per-user resident idle preference. No model, shell or network access."""
import json
import os
from pathlib import Path
import re
import stat
import sys
import tempfile

VERSION = "nanshe.idle/1"


def location():
    win = os.name == "nt"
    root = Path(os.environ.get("LOCALAPPDATA" if win else "HOME", ""))
    if not root.is_absolute() or (win and str(root).startswith("\\\\")):
        raise ValueError("local profile required")
    return (root if win else root / ".config") / "SalixNanshe" / "resident.idle"


def status():
    result = dict(contract=VERSION, enabled=True, seconds=60, source="invalid")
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
            m = re.fullmatch(rb"nanshe.idle/1 ([01]) ([1-9][0-9]{0,2})\n", f.read(48))
        if m and int(m[2]) <= 600:
            result.update(enabled=m[1] == b"1", seconds=int(m[2]), source="saved")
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
    seconds = words[1] if len(words) == 2 else str(status()["seconds"])
    if not re.fullmatch(r"[1-9][0-9]{0,2}", seconds) or int(seconds) > 600:
        raise ValueError("expected 1..600 seconds")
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

"""Linux terminal-level Ctrl+C regression. Never run against a live research build."""
import os
from pathlib import Path
import pty
import select
import sys
import time


def read_until(fd, marker):
    limit = time.monotonic()+25
    data = bytearray()
    while marker not in data:
        if len(data)>131072 or not select.select([fd],[],[],max(0,limit-time.monotonic()))[0]:
            raise RuntimeError("operator terminal deadline or size limit")
        data.extend(os.read(fd,8192))
    print(data.decode().replace("\r",""),flush=True)
    return data


if __name__=="__main__":
    endpoint=Path(sys.argv[1]).resolve()
    pid,fd=pty.fork()
    if not pid:
        os.execl(sys.executable,sys.executable,"-B",str(Path(__file__).with_name("operator_demo.py")),
                 str(endpoint),"--interactive")
    prompt=b"role=auto >"
    try:
        if b"research scripted" not in read_until(fd,prompt):
            raise RuntimeError("requires scripted adapter")
        for command,marker,expected in [
            (b"/workspace on",prompt,b"Workspace ON"),
            (b"Review latest commit",prompt,b"orchard.fail"),
            (b"/online on",prompt,b"Online ON scripted"),
            (b"Research in detail: latest slowpoke release?",b"Research reading",b"research active"),
            (b"\x03",prompt,b"cancelled committed False CancelAck [1]"),
            (b"What is the latest SDL release?",prompt,b"https://en.wikipedia.org/"),
            (b"/diag",prompt,b"Turn 3 completed"),
            (b"/quit",b"Disconnected closed exit 0",b"Disconnected closed exit 0")]:
            os.write(fd,command+(b"\n" if command!=b"\x03" else b""))
            if expected not in read_until(fd,marker):
                raise RuntimeError("unexpected terminal status")
        if os.waitpid(pid,0)[1]:
            raise RuntimeError("unclean exit")
    finally:
        os.close(fd)

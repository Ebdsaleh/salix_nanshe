"""Long wall-clock witness. Run alone on a free pool with the endpoint path."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from resident_smoke import Client, EXE, KEY, check, snapshot_rows, write


def main():
    with tempfile.TemporaryDirectory(prefix="idle-soak-") as tmp:
        os.environ["LOCALAPPDATA" if os.name == "nt" else "HOME"] = tmp
        root = Path(tmp)
        model = root / "synthetic.gguf"
        write(model, "granite")
        store = root / "store"
        with Client(store, model) as client:
            ready = client.ready()
            check(ready["idle"] == dict(contract="nanshe.idle/2", enabled=False,
                                         seconds=3600, source="default"))
            first, _ = client.finish(1, client.start(1, "before silence"), "completed")
            print("idle start", ready["idle"], "PID", client.pid, flush=True)
            start = time.monotonic()
            # No polling, activity, policy changes or transport writes.
            time.sleep(615)
            elapsed = time.monotonic() - start
            check(elapsed >= 615 and client.events.empty())
            second, _ = client.finish(2, client.start(2, "after silence"), "completed")
            check(first["session"] == second["session"] and first["pin"] != second["pin"])
            check(len(snapshot_rows((store / (KEY+".sdp")).read_bytes(), KEY, False)) == 2)
            client.quit()
        pool = json.loads(subprocess.check_output([EXE, "--describe-pool"], timeout=5))
        check(pool["active"] == pool["ram_reserved_bytes"] == 0)
        print("PASS idle seconds", elapsed, "PID", client.pid, "load 1, two commits, released", pool)


if __name__ == "__main__":
    main()

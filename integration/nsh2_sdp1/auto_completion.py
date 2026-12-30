"""Real CPU sampling with a deterministic, untrained Qwen-profile GGUF."""
import os
import struct
import tempfile
from pathlib import Path
from resident_smoke import Client, KEY, check, snapshot_rows, write


def exercise(root):
    model = root / "long.gguf"
    pieces = [chr(65+i//26) + chr(97+i%26) for i in range(600)]
    write(model, "qwen2", chain=pieces)
    store = root / "auto"
    path = store / (KEY + ".sdp")
    pin = "new"
    for cap in (256, 0):
        with Client(store, model, profile="qwen4", extra=("--tokens", str(cap))) as c:
            c.ready()
            for n in range(1, 2 if cap else 3):
                ids = c.start(n, "What is Linky AI?" if n == 1 else "Tell me more.")
                r, _ = c.finish(n, ids, "partial" if cap else "completed")
                prompt, sampled, accepted = struct.unpack_from("<III", bytes.fromhex(r["final_hex"]), 4)
                print("cap", cap, "pid", c.pid, "turn", n, "prompt", prompt, "sampled", sampled,
                      "accepted", accepted, "outcome", r["outcome"], "stop", r["stop"],
                      "ack", r["acknowledged"], "commit", r["committed"], flush=True)
                check(c.previews and r["text"] == "".join(pieces[:cap or 600]))
                if cap:
                    check((sampled, accepted, r["stop"]) == (256, 256, 4))
                    check(r["pin"] == "new" and not path.exists())
                else:
                    check((sampled, accepted, r["stop"]) == (601, 600, 1))
                    check(r["pin"] != pin and len(snapshot_rows(path.read_bytes(), KEY, False)) == n)
                    pin = r["pin"]
                    before = path.read_bytes()
                    c.send("submit", request=n, text="duplicate")
                    check(c.next("rejected")["reason"] == "replayed_request")
                    check(path.read_bytes() == before)
            c.quit()
    # Exhaust all three slices with genuine greedy sampling, no EOG in budget.
    overflow = root / "overflow.gguf"
    symbols = "abcdefghijklmnopqrstuvwxyz0123456789"
    write(overflow, "qwen2", chain=[symbols[i//36]+symbols[i%36] for i in range(1025)])
    with Client(root / "capped", overflow, profile="qwen4", extra=("--tokens", "0")) as c:
        c.ready()
        stopped, _ = c.finish(1, c.start(1, "Hello"), "cancelled", cancel=True)
        check(stopped["stop"] == 8 and stopped["pin"] == "new")
        r, _ = c.finish(2, c.start(2, "Hello again"), "partial")
        check(struct.unpack_from("<II", bytes.fromhex(r["final_hex"]), 8) == (1024, 1024))
        check(r["stop"] == 4 and r["pin"] == "new")
        check(not (root / "capped" / (KEY + ".sdp")).exists())
        print("PASS automatic ceiling 1024, stop 4, partial acknowledged without commit")
        c.quit()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        os.environ["LOCALAPPDATA" if os.name == "nt" else "HOME"] = tmp
        exercise(Path(tmp))

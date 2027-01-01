"""Real supervised CPU resident, offline synthetic weights. No trained quality claim."""
import os
from pathlib import Path
import tempfile

from resident_smoke import Client, KEY, check, snapshot_rows, write


def exercise(root):
    store = root / "capacity"
    snapshot = store / (KEY + ".sdp")
    args = ("--context", "8192", "--tokens", "1536", "--generation-ms", "120000")
    question = "x" * 4078 + "🌿"
    # GPT-2 reversible byte alphabet used in tiny_model. Deliberately straddle
    # the output boundary with a four-byte scalar in the last case.
    prefix = [str(i).zfill(4) + "z" * 61 for i in range(1008)]
    pin = "new"
    for index, end in enumerate(("a" * 12 + "🌿", "b" * 16, "c" * 15 + "🌿")):
        visible = set(range(33, 127)) | set(range(161, 173)) | set(range(174, 256))
        other = iter(range(256, 512))
        symbols = [chr(i if i in visible else next(other)) for i in range(256)]
        final = "".join(symbols[b] for b in end.encode())
        model = root / f"capacity-{index}.gguf"
        write(model, "qwen2", context=8192, chain=prefix + [final])
        with Client(store, model, pin=pin, profile="qwen4", extra=args) as c:
            ready = c.ready()
            caps = ready["capabilities"]
            check(ready["pin"] == pin and caps["max_prompt"] == 4082 and caps["max_body"] == 65536)
            n = 1
            if not index:
                for bad in (question + "x", "x"*4083, "\ud800", "a\x00b"):
                    c.send("submit", request=1, text=bad)
                    check(c.next("rejected")["reason"] == "prompt")
                stopped, _ = c.finish(1, c.start(1, question), "cancelled", cancel=True)
                check(stopped["pin"] == "new" and not snapshot.exists())
                n += 1
            previous = snapshot.read_bytes() if index else None
            prompt = "y"*4082 if index == 1 else question
            complete = index < 2
            event, _ = c.finish(n, c.start(n, prompt), "completed" if complete else "partial")
            expected = "".join(prefix) + (end if complete else end[:-1])
            check(event["text"] == expected and len(c.previews) > 1)
            check(event["stop"] == (1 if complete else 6))
            data = snapshot.read_bytes()
            if complete:
                rows = snapshot_rows(data, KEY, False)
                check(len(rows) == 1 and rows[0][3:] == (prompt.encode(), expected.encode()))
                check(event["pin"] != pin and len(data) == 69989)
                pin = event["pin"]
            else:
                check(data == previous and event["pin"] == pin)
            print("PASS prompt", len(prompt.encode()), "reply", len(expected.encode()),
                  "stop", event["stop"], "committed", complete, "snapshot", len(data))
            c.quit()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        os.environ["LOCALAPPDATA" if os.name == "nt" else "HOME"] = tmp
        exercise(Path(tmp))

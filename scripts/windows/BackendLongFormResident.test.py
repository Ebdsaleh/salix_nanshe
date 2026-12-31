"""Run with integration/nsh2_sdp1 on PYTHONPATH and nanshe-packet as argv[1]."""
import os
import struct
import tempfile
from pathlib import Path
from resident_smoke import Client, KEY, check, snapshot_rows, write


def exercise(root):
    model = root / "long.gguf"
    alphabet = "abcdefghijklmnopqrstuvwxyz0123456789"
    chain = [alphabet[i // 36] + alphabet[i % 36] for i in range(900)]
    write(model, "qwen2", chain=chain)
    store = root / "store"
    path = store / (KEY + ".sdp")
    for cap in (768, 0):
        with Client(store, model, profile="qwen4", extra=("--tokens", str(cap))) as client:
            client.ready()
            if not cap:
                cancelled, _ = client.finish(1, client.start(1, "Explain arithmetic."),
                                             "cancelled", cancel=True)
                check(cancelled["stop"] == 8 and not path.exists())
            n = 1 if cap else 2
            event, _ = client.finish(n, client.start(n, "Explain arithmetic."),
                                     "partial" if cap else "completed")
            sampled, accepted = struct.unpack_from("<II", bytes.fromhex(event["final_hex"]), 8)
            print("cap", cap, "sampled", sampled, "accepted", accepted,
                  "stop", event["stop"], "committed", event["committed"], flush=True)
            check(client.previews and event["text"] == "".join(chain[:cap or 900]))
            if cap:
                check((sampled, accepted, event["stop"]) == (768, 768, 4))
                check(event["pin"] == "new" and not path.exists())
            else:
                check((sampled, accepted, event["stop"]) == (901, 900, 1))
                check(len(snapshot_rows(path.read_bytes(), KEY, False)) == 1)
            client.quit()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        os.environ["LOCALAPPDATA" if os.name == "nt" else "HOME"] = tmp
        exercise(Path(tmp))

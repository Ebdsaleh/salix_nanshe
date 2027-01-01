"""Offline two-turn witness. Pass the endpoint first, then --fixture or --model PATH [--cuda-pci BDF]."""
import argparse
import json
from pathlib import Path
import secrets
import struct
import tempfile

from resident import device_key
from resident_smoke import Client, check, write


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("endpoint", type=Path)
    group = p.add_mutually_exclusive_group(required=True)
    group.add_argument("--fixture", action="store_true")
    group.add_argument("--model", type=Path)
    p.add_argument("--cuda-pci")
    args = p.parse_args()
    gpu = args.cuda_pci is not None
    check(not (gpu and args.fixture))
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        model = args.model or root / "fixture.gguf"
        if args.fixture:
            write(model, "qwen2")
        check(model.is_file())
        extra = ["--threads", "4", "--tokens", "0", "--gpu-layers", "12" if gpu else "0"]
        if gpu:
            extra += ["--cuda-pci", args.cuda_pci]
        marker = "CORAL-" + secrets.token_hex(4).upper()
        history = []
        with Client(root / "store", model.resolve(), profile="qwen4", extra=extra) as c:
            c.event_timeout = 255  # observation only, endpoint retains its own deadlines
            ready = c.ready("cuda" if gpu else "cpu")
            print(json.dumps(dict(pid=c.pid, profile="qwen4", fixture=args.fixture, marker=marker,
                                  capabilities=ready["capabilities"])), flush=True)
            for n, prompt in enumerate((
                    "Remember the marker " + marker + ". Write a short C++17 function named twice "
                    "that doubles an unsigned integer. Return only the function.",
                    "What exact marker did I give you? Reply only with that marker."), 1):
                r, rejected = c.finish(n, c.start(n, prompt), "completed")
                c.send("diag", turn=n)
                diag = c.next("diag")["accounting"]
                print(json.dumps(dict(terminal=r, diag=diag)), flush=True)
                data = bytes.fromhex(r["final_hex"])
                count, sampled, accepted, emitted, context, size = struct.unpack_from("<6I", data, 4)
                check(not rejected and r["stop"] == 1 and data[3] == (2 if gpu else 1))
                check(c.previews and 0 < emitted <= accepted <= sampled and count and context and size)
                check(diag["complete"] and diag["committed"] and diag["ticket"] == r["ticket"])
                calls = [a for op in diag["operations"] for a in op["calls"] if a["committed"]]
                check(len(calls) == 1 and calls[0]["evaluated_min"] == count and calls[0]["output"] == accepted)
                if gpu:
                    cuda = calls[0]["cuda"]
                    check(cuda["pci_key"] == device_key(args.cuda_pci))
                    check(cuda["prefill_layers"] == cuda["decode_layers"] == 12)
                    check(0 < cuda["device_weight_bytes"] <= cuda["device_buffer_bytes"])
                else:
                    check("cuda" not in calls[0])
                history.append(r)
            c.quit()
        a, b = history
        check(a["session"] == b["session"] and a["ticket"] != b["ticket"] and a["pin"] != b["pin"])
        if not args.fixture:
            exact = b["text"].strip() == marker
            print(json.dumps(dict(observer="nanshe.recall/1", exact=exact, pid=c.pid,
                                  marker=marker, tickets=[a["ticket"], b["ticket"]])), flush=True)
            check("twice" in a["text"] and exact)
        print("PASS synthetic transport only" if args.fixture else
              "PASS transport and exact recall. Inspect generated C++ for correctness. Do not execute it.")


if __name__ == "__main__":
    main()

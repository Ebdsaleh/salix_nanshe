"""End-to-end resident routing with synthetic Granite and private test state."""
import sys
import tempfile
from pathlib import Path
from resident_smoke import Client, write, check, KEY, snapshot_rows

policy = dict(local_notes=True, online_research=True, online=True, fallback=True)


def demo(root):
    store = root / "conversation"
    state = store / "extensions"
    store.mkdir(mode=0o700)
    state.mkdir(mode=0o700)
    flags = state / "extensions.txt"
    flags.write_text("NSEXT1\nlocal_notes 1\nonline_research 1\n")
    (state / "notes.txt").write_text("NSNOTE1\nNOTE 0 orbit 73\nNOTE 1 other\n")
    model = root / "fixture.gguf"
    write(model, "granite")
    with Client(store, model) as c:
        c.ready()
        c.send("submit", request=1, text="list my notes", settings=dict(policy, command="add"))
        check(c.next("rejected")["reason"] == "settings")
        def turn(i, text, outcome="completed", **opts):
            ids = c.start(i, text, settings=dict(policy, **opts))
            e, _ = c.finish(i, ids, outcome)
            print(text, repr(e["text"][:150]), flush=True)
            return e
        first = turn(1, "list my notes")
        check("NOTES count=2" in first["text"])
        check(turn(2, "list my notes", "refused", local_notes=False)["pin"] == first["pin"])
        flags.write_text("NSEXT1\nlocal_notes 0\nonline_research 1\n")
        check(turn(3, "list my notes", "refused")["pin"] == first["pin"])
        flags.write_text("NSEXT1\nlocal_notes 1\nonline_research 1\n")
        check(turn(4, "latest news", "refused", online=False)["pin"] == first["pin"])
        found = turn(5, "search my notes for orbit")
        check("orbit 73" in found["text"] and "other" not in found["text"])
        if "--fixture" in sys.argv:
            check("example.invalid" in turn(6, "latest news")["text"])
            retry = turn(7, "Who wrote it?")
            check(not c.previews and retry["text"].startswith("[online_research/ask]"))
        else:
            turn(6, "latest news", "refused")
        ids = c.start(8, "x" * 850, settings=policy)
        c.send("cancel", request=8, ticket=ids[0])
        stopped, _ = c.finish(8, ids, "cancelled")
        check(stopped["cancel_acks"])
        final = turn(9, "list my notes")
        check("orbit 73" in final["text"])
        rows = snapshot_rows((store / (KEY + ".sdp")).read_bytes(), KEY, False)
        check(rows[-1][3:] == (b"list my notes", final["text"].encode()))
        if "--fixture" in sys.argv:
            check(rows[-2][3:] == (b"Who wrote it?", retry["text"].encode()))
        c.quit()
    with Client(store, model, final["pin"]) as c:
        c.ready()
        turn(10, "search my notes for orbit")
        c.quit()
    print("PASS typed resident extension workflow")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="routing ") as tmp:
        demo(Path(tmp))

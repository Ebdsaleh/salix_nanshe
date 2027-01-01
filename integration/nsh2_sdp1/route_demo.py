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
        mode = c.ready()["capabilities"]["resident_research"]
        print("resident research", mode, flush=True)
        if "--fixture" in sys.argv:
            check(mode == "scripted")
        if "--live" in sys.argv:
            check(mode == "live")
        c.send("submit", request=1, text="list my notes", settings=dict(policy, command="add"))
        check(c.next("rejected")["reason"] == "settings")
        def turn(i, text, outcome="completed", **opts):
            ids = c.start(i, text, settings=dict(policy, **opts))
            e, _ = c.finish(i, ids, outcome)
            print(text, c.research, repr(e["text"][:150]), flush=True)
            return e
        first = turn(1, "list my notes")
        check("NOTES count=2" in first["text"])
        check(turn(2, "list my notes", "refused", local_notes=False)["pin"] == first["pin"])
        flags.write_text("NSEXT1\nlocal_notes 0\nonline_research 1\n")
        check(turn(3, "list my notes", "refused")["pin"] == first["pin"])
        flags.write_text("NSEXT1\nlocal_notes 1\nonline_research 1\n")
        check(turn(4, "latest news", "refused", online=False)["pin"] == first["pin"])
        check(c.research == ["offline"])
        found = turn(5, "search my notes for orbit")
        check("orbit 73" in found["text"] and "other" not in found["text"])
        if "--fixture" in sys.argv:
            question = "What is the latest SDL release?"
            cited = turn(6, question)
            check("9.9.9" in cited["text"] and "https://en.wikipedia.org/" in cited["text"])
            retry = turn(7, "What is the SDL release?")
            check(not c.previews and retry["text"].startswith("[online_research/ask]"))
        else:
            turn(6, "latest news", "refused", online_research=False)
            check(c.research == ["disabled"])
        if mode == "live":
            # No provider call. This question trips the real runner's credential guard.
            turn(7, "latest API key policy?", "refused")
            check(c.research == ["no_evidence"])
        ids = c.start(8, "x" * 850, settings=policy)
        c.send("cancel", request=8, ticket=ids[0])
        stopped, _ = c.finish(8, ids, "cancelled")
        check(stopped["cancel_acks"])
        final = turn(9, "list my notes")
        check("orbit 73" in final["text"])
        rows = snapshot_rows((store / (KEY + ".sdp")).read_bytes(), KEY, False)
        check(rows[-1][3:] == (b"list my notes", final["text"].encode()))
        if "--fixture" in sys.argv:
            check(rows[-2][3:] == (b"What is the SDL release?", retry["text"].encode()))
        flags.write_text("NSEXT1\nlocal_notes 1\nonline_research 0\n")
        check(turn(10, "latest news", "refused")["pin"] == final["pin"])
        check(c.research == ["disabled"])
        flags.write_text("NSEXT1\nlocal_notes 1\nonline_research 1\n")
        if "--fixture" in sys.argv:
            check(turn(11, "what is the latest zorpflux release?", "refused")["pin"] == final["pin"])
            check("no_evidence" in c.research)
            ids = c.start(12, "latest slowpoke release?", settings=policy)
            for _ in range(6):
                progress = c.next("research")
                if progress["status"] == "reading":
                    break
            check(progress["status"] == "reading" and progress["ticket"] == ids[0])
            c.send("status")
            active = c.next("status")["accounting"]
            check(active["operation"] == "research" and active["active_request"] == 12)
            c.send("diag", turn=12)
            detail = c.next("diag")["accounting"]
            check(detail["result"] == "active" and not detail["complete"] and not detail["tokens"]["calls"])
            print("PASS active research status and zero model calls", flush=True)
            c.send("cancel", request=12, ticket=ids[0])
            stopped, _ = c.finish(12, ids, "cancelled")
            check(stopped["cancel_acks"] and stopped["pin"] == final["pin"] and "cancelled" in c.research)
            check("runner_stopped" in c.research)
            print("Stop during read", c.research, flush=True)
            final = turn(13, question)
            check("9.9.9" in final["text"])
        if "--live" in sys.argv:
            final = turn(14, "What is the latest SDL release?")
            check("https://" in final["text"] and "cited" in c.research)
        c.quit()
    with Client(store, model, final["pin"]) as c:
        mode = c.ready()["capabilities"]["resident_research"]
        print("resident research", mode, flush=True)
        if "--fixture" in sys.argv:
            check(mode == "scripted")
        if "--live" in sys.argv:
            check(mode == "live")
        turn(10, "search my notes for orbit")
        c.quit()
    print("PASS typed resident extension workflow")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="routing ") as tmp:
        demo(Path(tmp))

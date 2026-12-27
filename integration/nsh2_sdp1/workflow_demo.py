"""One request, multiple registered extensions and one acknowledged generation."""
import json
from pathlib import Path
import tempfile
from workspace_demo import Client, check, setup, snapshot_rows, KEY

review = "Inspect the latest local commit, identify affected source functions, and check whether the available tests passed."
compare = ("Compare SDL2 and SDL3, explain their important API differences, and identify "
           "which changes could affect an existing SDL2 game.")


def demo(root):
    store, a, config, flags, head, path, state, project, _git = setup(root)
    # Mixed commit must retain source candidates without passing private values
    # into the resident response, diagnostics or acknowledged conversation.
    secret = "R04_PRIVATE_RESIDENT_SENTINEL"
    (project/".env").write_text(secret+"=fixture\n")
    _git("add",".env")
    _git("commit","--amend","--no-edit","-q")
    head = _git("rev-parse","HEAD")
    with Client(store, a, extra=("--catalog", config)) as c:
        mode = c.ready()["capabilities"]["resident_research"]

        def submit(n, text, switch=None, **policy):
            c.send("submit", request=n, text=text, settings=dict(flags, **policy))
            if switch:
                load = c.next("loading")
                check(load["model"] == switch and c.next("loaded")["model"] == switch)
                c.pid = load["pid"]
            cid = c.next("negotiated")["correlation"]
            return c.next("accepted")["ticket"], cid

        def diag(n):
            c.send("diag", turn=n)
            d = c.next("diag")["accounting"]
            print("trace", n, json.dumps(d), flush=True)
            check(d["complete"] and all(not op["calls"] for op in d["operations"]
                  if op["operation"] != "answer"))
            return d

        def turn(n, text, switch=None, expected="completed"):
            event, _ = c.finish(n, submit(n, text, switch), expected)
            print(text, event["text"], flush=True)
            d = diag(n)
            calls = [call for op in d["operations"] for call in op["calls"]]
            check(d["tokens"]["calls"] == len(calls))
            check(sum(call["committed"] for call in calls) == int(expected == "completed"))
            check(all(call["retried"] and call["result"] == "refused" for call in calls[:-1]))
            check(sum(call["total"] for call in calls) == d["tokens"]["total"])
            c.send("status")
            print("RSS", c.next("status")["accounting"]["resources"])
            return event["text"], d

        for text, overrides, reason in [(review,dict(build_evidence=False),"operation_disabled"),
                (review,dict(root="/"),"settings"), (compare,{},"operation_disabled")]:
            c.send("submit", request=1, text=text, settings=dict(flags, **overrides))
            check(c.next("rejected")["reason"] == reason)
            print("preflight", reason)
        flags["evidence_integrity"] = True
        body, d = turn(1, review, "local-b")
        check(secret not in body and secret not in json.dumps(d) and secret.encode() not in path.read_bytes())
        print("PASS mixed-commit resident response, diagnostic and history sentinel check")
        flags["evidence_integrity"] = False
        check("HELD: checksum not verified" in body and d["operations"][-2]["reason"]=="unavailable")
        check(d["model"] == "local-b" and d["plan"] == "review")
        check([op["operation"] for op in d["operations"]] == ["route","show","lookup","lookup","summary","failures","integrity","answer"])
        check(all(s in body for s in [head,"src/tree.cpp","OrchardCount","CountSeeds","fail.junit.xml","failed=1","orchard.fail"]))
        check([op["depends_on"] for op in d["operations"]] == [[],[],[2],[2],[2],[5],[2,3,4,5,6],[2,3,4,5,6,7]])
        check(d["tokens"]["calls"] == 1)
        (project/"fail.junit.xml").unlink()
        partial, missing = turn(2, "Review latest commit")
        check("partial: test results unavailable" in partial)
        check(missing["operations"][4]["result"] == "refused")
        saved = path.read_bytes()
        config_file = state/"extensions.txt"
        old = config_file.read_text()
        config_file.write_text(old.replace("git_workspace 1","git_workspace 0"))
        turn(3, review, expected="refused")
        config_file.write_text(old)
        turn(4, "Read file ../outside.txt", expected="refused")
        check(saved == path.read_bytes())
        _, notes = turn(5, "list my notes", "local-a")
        granite = notes["tokens"]["calls"]
        if mode == "scripted":
            saved = path.read_bytes()
            flags["online"] = True
            ids = submit(6, "Research in detail: latest slowpoke release?")
            for _ in range(6):
                progress = c.next("research")
                if progress["status"] == "reading":
                    break
            check(progress["status"] == "reading")
            c.send("cancel", request=6, ticket=ids[0])
            stopped, _ = c.finish(6, ids, "cancelled")
            check(stopped["cancel_acks"] and "runner_stopped" in c.research and saved == path.read_bytes())
            check(not diag(6)["tokens"]["calls"])
            answer, d = turn(7, compare)
            check("online_research/detail" in answer and "https://" in answer)
            payload = json.loads(answer.split(" untrusted]\n",1)[1])
            check(payload["contract"] == "nanshe.research-detail/1" and payload["synthetic"] and len(payload["sources"]) >= 2)
            check(all(src["url"].startswith("https://") and len(src["sha256"]) == 64
                      for src in payload["sources"]))
            granite += d["tokens"]["calls"]
            print("detail", len(payload["sources"]), "sources")
            pages = [o["evidence_bytes"] for o in d["operations"] if o["operation"]=="detail"]
            check(len(pages)==payload["pages"] and 3<=len(pages)<=6 and max(pages)<=8192)
            check(sum(pages)==payload["bytes"])
            refs = {s["n"]:s["id"] for s in payload["sources"]}
            claims = {c["id"]:c["n"] for c in payload["claims"]}
            check(claims and all(refs[c["n"]]==c["source"] for c in payload["claims"]))
            check(payload["conflicts"] and all(claims[side["claim"]]==side["n"]
                  for conflict in payload["conflicts"] for side in conflict["sides"]))
            print("same-session records received, fixture cross-session denial gate passed")
            print("pages",pages,"claims",len(claims),"conflicts",len(payload["conflicts"]))
        rows = snapshot_rows(path.read_bytes(), KEY, False)
        check(rows[0][3] == review.encode() and len(rows) == 3 + int(mode=="scripted"))
        c.send("status")
        status = c.next("status")["accounting"]
        print("models", status["by_model"])
        check(status["by_model"]["local-b"]["calls"] == 2)
        check(status["by_model"]["local-a"]["calls"] == granite)
        c.quit()
    print("PASS workflow", mode)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="workflow ") as tmp:
        demo(Path(tmp))

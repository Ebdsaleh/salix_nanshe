"""Separate JSONL client, single-slot governor, two synthetic CPU GGUFs."""
import subprocess
import json
import tempfile
from pathlib import Path
from resident_smoke import Client, KEY, check, write, snapshot_rows


def setup(root):
    a, b = root / "answer.gguf", root / "analysis.gguf"
    write(a, "granite")
    write(b, "qwen2")
    def spec(mid, role, profile, path, **extra):
        row = dict(id=mid, path=str(path), roles=[role], profile=profile,
                   backend="cpu", enabled=True, min_ram_mib=64, threads=1)
        row.update(extra)
        return row
    config = root / "models.json"
    config.write_text(json.dumps(dict(contract="nanshe.models/1", pool_mib=96,
        roles={"answer":"local-a", "analysis":"local-b"}, routes={k:"analysis" for k in ("overview","lookup","read","status","log","summary","failures","review")}, models=[
        spec("local-a", "answer", "granite", a), spec("local-b", "analysis", "qwen4", b),
        spec("missing", "analysis", "qwen4", root/"missing.gguf"),
        spec("disabled", "analysis", "qwen4", b, enabled=False),
        spec("oversize", "analysis", "qwen4", b, min_ram_mib=128),
        spec("gpu", "analysis", "qwen4", b, backend="cuda"),
        spec("wrong", "analysis", "granite", b)])))
    store = root / "private"
    store.mkdir(mode=0o700)
    state = store / "extensions"
    state.mkdir(mode=0o700)
    project = root / "workspace"
    project.mkdir()
    (state/"workspace.txt").write_text(str(project)+"\n")
    flags = dict(local_files=True, project_context=True, git_workspace=True, build_evidence=True,
                 local_notes=True, online_research=True)
    (state/"extensions.txt").write_text("NSEXT1\n"+"".join(k+" 1\n" for k in flags))
    (state/"notes.txt").write_text("NSNOTE1\nNOTE 0 notebook example\n")
    flags.update(online=False, fallback=False)
    def git(*args):
        return subprocess.check_output(["git","-c","core.hooksPath=/dev/null","-c","user.name=Demo",
            "-c","user.email=demo@example.invalid",*args], cwd=project).decode().strip()
    git("init","-q")
    (project/"README.md").write_text("Orchard guide\n")
    (project/"src").mkdir()
    (project/"src/tree.cpp").write_text("int OrchardCount() { return 37; }\nint CountSeeds() { return 11; }\n")
    git("remote","add","origin","https://example.invalid/fixture.git")
    git("add",".")
    git("commit","-qm","Plant trees")
    head = git("rev-parse","HEAD")
    (project/"README.md").write_text("Orchard guide revision\n")
    (project/"fail.junit.xml").write_text('<testsuite tests="1" failures="1"><testcase name="orchard.fail">'
        '<failure message="expected 37">wrong count</failure></testcase></testsuite>\n')
    (root/"outside.txt").write_text("secret outside")
    path = store / (KEY + ".sdp")
    return store, a, config, flags, head, path, state, project, git


def demo(root):
    store, a, config, flags, head, path, state, project, git = setup(root)
    with Client(store,a,extra=("--catalog", config)) as c:
        mode = c.ready()["capabilities"]["resident_research"]
        def submit(n, text, **extra):
            c.send("submit", request=n, text=text, settings=flags, **extra)
        def turn(n, text, operation, marker, model="local-b", switch=False):
            print(n, text, flush=True)
            submit(n,text)
            if switch:
                loading=c.next("loading")
                check(loading["model"]==model and c.next("loaded")["model"]==model)
                c.pid=loading["pid"]
            corr=c.next("negotiated")["correlation"]
            ticket=c.next("accepted")["ticket"]
            done,_=c.finish(n,(ticket,corr),"completed" if marker else "refused")
            c.send("diag",turn=n)
            d=c.next("diag")["accounting"]
            print(done["text"], d["plan"], d["tokens"], flush=True)
            check(d["plan"]==operation and d["model"]==model)
            op=d["operations"][1]
            check(op["operation"]==operation and not op["calls"])
            if marker:
                check(marker in done["text"] and op["result"]=="completed" and
                      d["tokens"]["input"]>0 and d["tokens"]["output"]>0)
            else:
                check(not done["text"] and not d["tokens"]["calls"])
            c.send("status")
            status = c.next("status")
            check(status["catalog"]["resident"] == model)
            print("sample",n,model,status["accounting"]["resources"])
            return done
        flags["project_context"]=False
        submit(1,"Inspect project")
        check(c.next("rejected")["reason"]=="operation_disabled")
        flags["project_context"]=True
        submit(1,"Inspect project",selection=dict(role="analysis",model="missing"))
        check(c.next("rejected")["reason"]=="model_unavailable")
        c.send("submit",request=1,text="Inspect project",settings=dict(flags,root=str(root)))
        check(c.next("rejected")["reason"]=="settings")
        print("preflight refused disabled extension, missing model, client root override")
        turn(1,"Inspect project","overview","README.md",switch=True)
        turn(2,"Find symbol OrchardCount","lookup","return 37")
        turn(3,"Read file README.md","read","guide revision")
        turn(4,"Show Git status","status","README.md")
        turn(5,"Show recent commits","log",head)
        turn(6,"Show build summary","summary","COUNTS passed=0 failed=1")
        last=turn(7,"Show test failures","failures","orchard.fail")
        saved=path.read_bytes()
        turn(8,"Read file ../outside.txt","read",None)
        git("config","core.fsmonitor","false")
        turn(9,"Show Git status","status",None)
        git("config","--unset","core.fsmonitor")
        (state/"extensions.txt").write_text((state/"extensions.txt").read_text().replace(
            "local_files 1","local_files 0"))
        turn(10,"Read file README.md","read",None)
        check(saved==path.read_bytes())
        submit(11,"list my notes")
        event=c.next("loading")
        c.send("cancel",request=11,ticket=event["ticket"])
        c.next("stop_requested")
        stopped=c.next("transition_cancelled")
        print("Stop",stopped["exit"])
        check(stopped["pin"]==last["pin"] and saved==path.read_bytes())
        turn(12,"list my notes","list","notebook example","local-a",True)
        if mode=="scripted":
            flags["online"]=True
            turn(13,"What is the latest SDL release?","research","https://en.wikipedia.org/","local-a")
        rows=snapshot_rows(path.read_bytes(),KEY,False)
        check(len(rows)==4 and b"Show test failures" in [r[3] for r in rows])
        c.send("status")
        status=c.next("status")
        t=status["accounting"]
        print(json.dumps(status))
        check(t["by_model"]["local-b"]["calls"]==7 and
              t["by_model"]["local-a"]["calls"]==1+(mode=="scripted") and
              t["tokens"]["total"]==sum(v["total"] for v in t["by_model"].values()))
        c.quit()
    print("PASS workspace",mode)


if __name__=="__main__":
    with tempfile.TemporaryDirectory(prefix="project demo ") as tmp:
        demo(Path(tmp))

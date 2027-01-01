"""Drive the actual interactive console through pipes, using disposable synthetic weights."""
import os
import queue
import subprocess
import sys
import tempfile
import threading
from pathlib import Path
from workspace_demo import setup, KEY, check, snapshot_rows

HERE=Path(__file__).parent
EXE=Path(sys.argv[1]).resolve()


def demo(root):
    store, model, catalog, _, head, history, state, project, _=setup(root)
    args=[sys.executable,"-B",HERE/"resident_operator.py",store,KEY]
    start=args+["--start",EXE,"--model",model,"--profile","granite","--catalog",catalog]

    if "--interactive" in sys.argv:
        import signal
        print("Disposable synthetic models and project. Answers prove plumbing only.")
        print("Try /workspace on, Review latest commit, /diag and /quit.")
        child=subprocess.Popen(start)
        signal.signal(signal.SIGINT,signal.SIG_IGN)
        sys.exit(child.wait())

    def open_console(cmd, fds=()):
        global proc, messages
        proc=subprocess.Popen(cmd,stdin=subprocess.PIPE,stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT,pass_fds=fds,text=True,encoding="utf-8")
        messages=queue.Queue()
        def drain(pipe,events):
            for line in pipe:
                events.put(line.rstrip())
            events.put(None)
        threading.Thread(target=drain,args=(proc.stdout,messages),daemon=True).start()

    def exchange(command,*want,until=">"):
        if command:
            print("YOU",command,flush=True)
            print(command,file=proc.stdin,flush=True)
        lines=[]
        while True:
            line=messages.get(timeout=20)
            if line is None:
                check(until is None)
                break
            print(line,flush=True)
            lines.append(line)
            if until and (line.startswith("nanshe ") and line.endswith(">") if until==">" else until in line):
                break
        text="\n".join(lines)
        for word in want:
            if word not in text:
                raise AssertionError(word)
        return text

    def close():
        exchange("/quit",until=None)
        check(proc.wait(timeout=10)==0)
        proc.stdin.close()
        proc.stdout.close()

    host=None
    if os.name!="nt":
        host=subprocess.Popen([sys.executable,"-B",HERE/"resident_client.py",EXE,store,KEY,"granite",
                               model,"--catalog",catalog],stderr=subprocess.DEVNULL,stdin=subprocess.PIPE,stdout=subprocess.PIPE)
        fds=(host.stdout.fileno(),host.stdin.fileno())
        open_console(args+["--attach",*map(str,fds)],fds)
        host.stdin.close()
        host.stdout.close()
    else:
        open_console(start)
    initial=exchange("", "Restored committed rows 0","offline","evidence_integrity HELD")
    if host:
        check("Attaching" in initial)
    duplicate=subprocess.run(start,input=b"/quit\n",capture_output=True,timeout=10)
    check(duplicate.returncode!=0 and b"Operator blocked" in duplicate.stderr)
    print("PASS duplicate operator refused")
    exchange("/readiness","registered True","portable Git HELD","evidence_integrity HELD")
    exchange("/plan SDL2 vs SDL3","Plan only detailed","Requires online_research")
    exchange("/plan Tell me a story","No extension matched")
    exchange("/plan Review latest commit","Plan only review analysis","Optional evidence_integrity HELD")
    check(not history.exists() or not snapshot_rows(history.read_bytes(),KEY,False))
    exchange("/extension evidence_integrity on","evidence_integrity HELD")
    exchange("SDL2 vs SDL3","Research unavailable" if "research unavailable" in initial else "Research offline")
    exchange("/models","local-a","local-b","model_unavailable")
    exchange("/extensions","git_workspace available True enabled True")
    exchange("Inspect project","operation_disabled")
    disabled=(state/"extensions.txt").read_text()
    (state/"extensions.txt").write_text(disabled.replace("local_notes 1","local_notes 0"))
    exchange("/extensions","local_notes available True enabled False")
    exchange("list my notes","operation_disabled")
    (state/"extensions.txt").write_text(disabled)
    exchange("/extensions","local_notes available True enabled True")
    exchange("/workspace /unapproved", "Workspace refused")
    exchange("/workspace on","Workspace ON")
    exchange("Inspect project","README.md","Preview","completed")
    exchange("Show recent commits",head)
    exchange("Show build summary","failed=1")
    exchange("Review latest commit","OrchardCount","CountSeeds","orchard.fail","Operation")
    exchange("/diag","Step","input","measured","lookup")
    exchange("Read file ../outside.txt","refused")
    exchange("/role answer","role=answer")
    exchange("list my notes","notebook example","local-a")
    exchange("What is the latest SDL release?","operation_disabled")
    question="Compare SDL2 and SDL3 in rendering, input handling, API compatibility and migration requirements."
    exchange(question,"operation_disabled")
    if "research scripted" in initial:
        exchange("/extension online_research off","preference")
        exchange("/online on","Online OFF")
        exchange(question,"operation_disabled","Research disabled")
        exchange("/extension online_research on","preference")
        exchange("/online on","Online ON scripted")
        exchange(question,"API compatibility — conflicting","migration requirements — missing","input handling — supported-by-source")
        exchange("/diag","detail","measured")
        exchange("Compare SDL2 and SDL3 in rendering, input handling, API compatibility, migration requirements, audio, licensing and performance.",
                 "licensing — not searched","performance — not searched")
        saved=history.read_bytes()
        exchange("Research in detail: latest slowpoke release?",until="Research reading")
        exchange("/stop","cancelled","CancelAck [1]")
        check(saved==history.read_bytes())
        exchange("What is the latest SDL release?","9.9.9","https://en.wikipedia.org/")
        exchange("/online off","Online OFF")
    exchange("/status","Usage local-a","Usage local-b")
    saved=history.read_bytes()
    exchange("/disconnect","Disconnected operator exit 0")
    exchange("/reconnect","Restored committed rows 4","offline")
    exchange("/history","latest SDL" if "research scripted" in initial else "list my notes")
    check(saved==history.read_bytes())
    if "research scripted" in initial:
        exchange("/online on","Online ON scripted")
        exchange("/plan How do SDL2 and SDL3 differ?","Requires online_research ready")
        exchange("SDL2 vs SDL3 "+"x"*200,"research_limit_200_bytes")
        for phrase in ("SDL2 vs SDL3","How do SDL2 and SDL3 differ?","Differences between SDL2 and SDL3",
                       "SDL2 compared to SDL3","Pros and cons of SDL2 and SDL3","Compare and contrast SDL2 and SDL3"):
            exchange(phrase,"Planned detailed","Coverage (source association only)","https://","committed True")
        exchange("/diag","detail","measured")
        exchange("/status","Usage local-a")
        saved=history.read_bytes()
        exchange("Research in detail: latest zorpflux release?","Insufficient cited evidence","committed False")
        check(saved==history.read_bytes())
    close()
    if host:
        check(host.wait(timeout=10)==0)
    stale=subprocess.run(start+["--pin","0"*64],input=b"/quit\n",capture_output=True,timeout=10)
    check(stale.returncode!=0 and b"Operator blocked" in stale.stderr and saved==history.read_bytes())
    print("PASS stale pin refused")
    open_console(start)
    exchange("","offline")
    exchange("/role analysis","role=analysis")
    exchange("/workspace on","Workspace ON")
    exchange("/extension git_workspace off","preference")
    exchange("/online on")
    exchange("/save","never saved")
    close()
    open_console(start)
    exchange("","Preferences restored analysis workspace True online OFF")
    exchange("/config","git_workspace")
    exchange("Show Git status","operation_disabled")
    exchange("Inspect project","local-b","README.md")
    saved=history.read_bytes()
    exchange("/workspace off")
    exchange("/role auto")
    exchange("/save")
    close()
    (state/"workspace.txt").unlink()
    (state/"extensions.txt").unlink()
    open_console(start+["--workspace",project,"--enable","local_notes,project_context"])
    exchange("","Restored committed rows 4","offline")
    exchange("/history","Compare and contrast" if "research scripted" in initial else "list my notes")
    exchange("/workspace on","Workspace ON")
    exchange("Show Git status","operation_disabled")
    exchange("Continue this conversation","committed True")
    rows=snapshot_rows(history.read_bytes(),KEY,False)
    check(rows[-1][3]==b"Continue this conversation" and rows[-2]==snapshot_rows(saved,KEY,False)[-1])
    close()
    print("PASS resident operator")


if __name__=="__main__":
    with tempfile.TemporaryDirectory(prefix="resident operator ") as tmp:
        demo(Path(tmp))

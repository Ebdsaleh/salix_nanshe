"""Private interactive console for nanshe.resident-client/1. No network listener."""
import argparse
import resident_idle
import hashlib
import json
import os
from pathlib import Path
import queue
import re
import signal
import stat
import subprocess
import sys
import tempfile
import threading

from resident import display
from resident_client import VERSION, unique
from witness import check, snapshot_rows

WORK = ("local_files", "project_context", "git_workspace", "build_evidence")
IDS = WORK + ("local_notes", "online_research")
HELP = ("/idle [on|off [seconds]] /status /plan QUESTION /readiness /models /extensions /role auto|answer|analysis /workspace on|off "
        "/extension ID on|off /save /config /online on|off /diag [turn] /history /stop /disconnect /reconnect /quit")
SECRET = re.compile(r"(?i)(?:password|secret|authorization|api[_-]?key|access[_-]?token)\s*[:=]|"
                    r"-----BEGIN .*PRIVATE KEY|(?:ghp_|github_pat_|sk-)[\w-]{12,}")


def say(*parts):
    print(*parts, flush=True)


def quoted(text, limit=3200):
    for line in display(text[:limit]).splitlines()[:40]:
        say("  |", "[sensitive line withheld]" if SECRET.search(line) else line[:500])
    if len(text)>limit or len(text.splitlines())>40:
        say("  | [display shortened]")


def result(text):
    body, sep, data = text.partition("\n[online_research/detail untrusted]\n")
    # Keep evidence displays short. Render the whole admitted chat body.
    for line in display(body).splitlines():
        say("  |", "[sensitive line withheld]" if SECRET.search(line) else line)
    if sep:
        try:
            payload = json.loads(data, object_pairs_hook=unique)
            check(payload["contract"]=="nanshe.research-detail/1")
            say("Research", display(payload["state"])[:32], "pages", int(payload["pages"]),
                "claims", len(payload["claims"]), "disagreements", len(payload["conflicts"]))
            if payload.get("coverage"):
                say("Coverage (source association only)", "synthetic" if payload["synthetic"] else "untrusted")
                for row in payload["coverage"]:
                    refs=" ".join(f"[{int(n)}]" for n in row["n"])
                    status=row["after"]
                    quoted(row["need"]+" — "+("not searched" if status=="not-checked" else status)+" "+refs)
            else:
                say("Aspect coverage unavailable")
            for source in payload["sources"][:12]:
                address = (source["url"] or "").split("?")[0].split("#")[0]
                if address.startswith("https://") and "@" not in address:
                    quoted("[{}] {}".format(int(source["n"]), address), 240)
            for conflict in payload["conflicts"][:5]:
                quoted("Disagreement: "+conflict["topic"], 160)
        except (TypeError, KeyError, ValueError, AttributeError):
            say("Detail unavailable for display")


def bounded(path, cap):
    check(not path.is_symlink() and path.is_file())
    with path.open("rb") as f:
        data = f.read(cap+1)
    check(len(data)<=cap)
    return data


class Journal:
    """Keep only a trusted digest alongside the existing validated SDP snapshot."""
    def __init__(self, store, key, pin):
        self.store, self.key = store, key
        self.path = store/(key+".sdp")
        self.marker = store/(key+".operator-pin")
        self.pin = pin or (bounded(self.marker,64).decode("ascii") if self.marker.exists() else "new")
        self.rows(self.pin)

    def rows(self, pin):
        if pin=="new":
            check(not self.path.exists() and not self.path.is_symlink())
            return []
        data = bounded(self.path, 72*1024)
        check(hashlib.sha256(data).hexdigest()==pin)
        return snapshot_rows(data,self.key,False)

    def commit(self, event):
        rows = self.rows(event["pin"])
        cid, _, _, _, answer = rows[-1]
        check(str(cid)==event["correlation"] and answer.decode()==event["text"])
        with tempfile.NamedTemporaryFile(dir=self.store,delete=False) as f:
            f.write(event["pin"].encode("ascii"))
            f.flush()
            os.fsync(f.fileno())
        os.replace(f.name,self.marker)
        self.pin = event["pin"]


class Console:
    def __init__(self, journal, reader, writer):
        self.log, self.reader, self.writer = journal, reader, writer
        self.inbox = queue.Queue(48)
        self.epoch, self.seq, self.rid = None, 0, 0
        self.online = self.workspace = self.busy = self.stopping = self.quitting = False
        self.ticket = self.correlation = self.delivery = None
        self.role, self.state = "auto", "connecting"
        self.records, self.catalog = {}, {}
        self.denied=set()
        self.pref=journal.store/(journal.key+".operator.json")
        self.restore=True
        self.last = 0
        self.verbose = False
        self.accepted = None
        self.failed = False
        self.waiting = True

    def send(self, op, **fields):
        data = json.dumps(dict(op=op,session=self.epoch,**fields),ensure_ascii=False).encode()
        check(len(data)<=32768)
        self.writer.write(data+b"\n")
        self.writer.flush()

    def read_events(self):
        try:
            while True:
                line = self.reader.readline(524289)
                if not line or len(line)>524288:
                    break
                self.inbox.put(("event",json.loads(line,object_pairs_hook=unique)))
        except (ValueError, OSError):
            pass
        self.inbox.put(("lost",None))

    def keyboard(self):
        try:
            while True:
                line = sys.stdin.readline(4097)
                if not line or len(line)>4096:
                    break
                self.inbox.put(("input",line.strip()))
        finally:
            self.inbox.put(("input","/quit"))

    def allowed(self, name):
        rec = self.records.get(name,{})
        return name not in self.denied and bool(rec.get("enabled") and rec.get("available"))

    def readiness(self, name):
        if name=="git_workspace" and os.name=="nt":
            return "Windows Git provider HELD"
        rec=self.records.get(name,{})
        if name=="evidence_integrity" or name=="pdf_workspace" or name not in IDS:
            return "integration HELD"
        if not rec.get("available") or (name=="online_research" and self.mode=="unavailable"):
            return "unavailable"
        if not self.allowed(name):
            return "disabled"
        if name=="online_research" and not self.online:
            return "offline"
        if name in WORK and not self.workspace:
            return "workspace OFF"
        if name=="git_workspace":
            if not os.access("/usr/bin/git",os.X_OK):
                return "Git executable unavailable"
            return "read-only, repository checked on use"
        return "ready"

    def show_readiness(self):
        for key in sorted(set(self.records)|set(IDS)|{"evidence_integrity"}):
            value=self.records.get(key,{})
            registered=key in self.records and (key!="online_research" or self.mode!="unavailable")
            say("Extension",key,"available",value.get("available",False),"enabled",value.get("enabled",False),
                "registered",registered,"effective",self.readiness(key))
        say("Git backend", "Windows built-in" if os.name=="nt" else "Linux Core GitRead",
            "| portable Git HELD | evidence_integrity HELD | production PDF HELD")
        say("Research provider",self.mode,"effective",self.readiness("online_research"))

    def preferences(self):
        return dict(version="nanshe.operator/1", role=self.role,
                    model=self.catalog.get("roles",{}).get(self.role),
                    disabled=sorted(self.denied),
                    workspace=hashlib.sha256(self.workspace_data).hexdigest() if self.workspace else None)

    def restore_preferences(self):
        if not self.pref.exists():
            return
        data=json.loads(bounded(self.pref,2048),object_pairs_hook=unique)
        check(isinstance(data,dict) and data.get("version")=="nanshe.operator/1"
              and set(data)==set(self.preferences()) and isinstance(data["disabled"],list)
              and set(data["disabled"])<=set(IDS))
        role=data["role"]
        check(role in ("auto","answer","analysis") and (role=="auto" or
              (data["model"] and self.catalog.get("roles",{}).get(role)==data["model"])))
        self.role=role
        self.denied=set(data["disabled"])
        if data["workspace"] is not None:
            self.workspace=bool(self.bound and hashlib.sha256(self.workspace_data).hexdigest()==data["workspace"]
                                and any(self.allowed(k) for k in WORK))
            if not self.workspace:
                say("Saved workspace unavailable or changed. Workspace OFF")
        say("Preferences restored",self.role,"workspace",self.workspace,"online OFF")

    def save(self):
        fd,path=tempfile.mkstemp(dir=self.log.store)
        try:
            with os.fdopen(fd,"w",encoding="utf-8") as out:
                json.dump(self.preferences(),out)
                out.flush()
                os.fsync(out.fileno())
            os.replace(path,self.pref)
        finally:
            Path(path).unlink(missing_ok=True)
        say("Saved local preferences. Online permission never saved.")

    def settings(self):
        return {**{k:self.workspace and self.allowed(k) for k in WORK},
                "local_notes":self.allowed("local_notes"),"online_research":self.allowed("online_research"),
                "online":self.online,"fallback":False}

    def prompt(self):
        self.waiting=False
        say("nanshe", self.state, "ONLINE" if self.online else "offline", "role="+self.role, ">")

    def stop(self):
        if self.ticket and self.stopping:
            self.send("cancel",request=self.rid,ticket=self.ticket)
            self.ticket=None

    def command(self, line):
        op, _, arg=line.partition(" ")
        if op=="/quit" and self.epoch is None:
            self.quitting=True
            return
        if op=="/quit":
            self.quitting=True
            if self.busy:
                self.stopping=True
                self.stop()
            else:
                self.send("close")
            return
        if op=="/stop" and self.busy:
            self.stopping=True
            self.stop()
            return
        if self.busy or self.waiting:
            say("Busy. Use /stop to cancel.")
            return
        if op=="/idle":
            try:
                say("Idle preference", resident_idle.configure(arg.split()))
            except (OSError, ValueError):
                say("Idle setting refused. Use /idle on|off [1..86400]")
            self.prompt()
            return
        if op=="/help":
            say(HELP)
        elif op=="/reconnect" and self.state=="disconnected":
            self.waiting=True
            self.send("recover")
            return
        elif op=="/history":
            for cid, _, _, user, answer in self.log.rows(self.log.pin):
                say("Committed",cid)
                quoted(user.decode(),180)
                quoted(answer.decode(),240)
        elif self.state!="ready":
            say("Unavailable. Use /reconnect after confirmed retirement.")
        elif op in ("/status","/models","/extensions","/readiness","/disconnect"):
            self.waiting=True
            self.verbose=True
            self.send({"/extensions":"observe","/readiness":"observe","/disconnect":"disconnect"}.get(op,"status"))
            return
        elif op=="/plan" and arg:
            self.waiting=True
            self.send("plan",text=arg,settings=self.settings())
            return
        elif op=="/diag":
            if not arg or (arg.isascii() and arg.isdigit() and len(arg)<=10):
                self.waiting=True
                self.send("diag",turn=int(arg or self.last))
                return
            say("Use /diag TURN")
        elif op=="/role" and arg in ("auto","answer","analysis"):
            if arg=="auto" or arg in self.catalog.get("roles",{}):
                self.role=arg
            else:
                say("Role unavailable")
        elif op=="/save" and not arg:
            self.save()
        elif op=="/config":
            say("Preferences",self.preferences(),"effective",self.settings())
        elif op=="/extension":
            name,_,mode=arg.partition(" ")
            if name=="evidence_integrity":
                say("evidence_integrity HELD")
            elif name not in IDS or mode not in ("on","off"):
                say("Use /extension ID on|off")
            elif mode=="on" and not all(self.records.get(name,{}).get(k) for k in ("enabled","available")):
                say("Extension refused by service")
            else:
                if mode=="on":
                    self.denied.discard(name)
                else:
                    self.denied.add(name)
                    if name=="online_research":
                        self.online=False
                say("Extension preference",name,mode)
        elif op=="/online" and arg in ("on","off"):
            self.online=arg=="on" and self.allowed("online_research")
            say("Online", "ON" if self.online else "OFF", self.mode)
        elif op=="/workspace":
            self.workspace=arg=="on" and self.bound and any(self.allowed(k) for k in WORK)
            say("Workspace", "ON" if self.workspace else "OFF" if arg=="off" else "refused")
        elif not line or line.startswith("/"):
            say(HELP)
        elif len(line.encode())>4082:
            say("Prompt exceeds 4082 UTF-8 bytes")
        else:
            selection={} if self.role=="auto" else {"selection":{"role":self.role}}
            if self.workspace and self.workspace_data!=bounded(self.log.store/"extensions"/"workspace.txt",2049):
                self.workspace=False
                say("Workspace changed. Restart with the authorised root.")
                self.bound=False
                self.prompt()
                return
            self.rid+=1
            self.busy=True
            self.accepted=None
            self.stopping=False
            self.preview=""
            self.ticket=self.correlation=self.delivery=None
            self.send("submit",request=self.rid,text=line,settings=self.settings(),**selection)
            say("Submitted",self.rid)
            return
        self.prompt()

    def report(self,e):
        self.catalog=e.get("catalog",{})
        caps=e.get("capabilities") or {}
        self.mode=caps.get("resident_research","unavailable")
        book=e.get("accounting") or {}
        say("Resident",e["pid"],self.catalog.get("resident",caps.get("profile")),
            "remaining",e["remaining"],"research",self.mode,"RSS",book.get("resources",{}).get("rss_bytes"))
        if "longform" in caps:
            say("Generation policy",caps["longform"])
        if "idle" in e:
            say("Idle preference",e["idle"])
        if not self.verbose:
            return
        say("Backend",caps.get("backend"),"layers",caps.get("requested_layers"),"PCI",caps.get("cuda_pci"))
        say("Effective",self.settings())
        self.verbose=False
        say("Roles",self.catalog.get("roles",{}),"routes",self.catalog.get("routes",{}))
        for model in self.catalog.get("models",[]):
            say("Model",model["id"],model["profile"],model["backend"],model["restriction"] or "available",
                "loads",model["loads"],"reuses",model["reuses"])
        for mid,t in book.get("by_model",{}).items():
            say("Usage",mid,"input",t["input"],"generated",t["output"],"evaluated_min",t["evaluated_min"])

    def event(self,e):
        name=e["event"]
        self.seq+=1
        check(e["contract"]==VERSION and e["seq"]==self.seq)
        if name=="connecting":
            check(self.waiting and self.epoch!=e["session"])
            self.epoch=e["session"]
            if self.quitting:
                self.send("close")
            say("Connecting")
            return
        check(self.epoch==e["session"])
        if name=="ready":
            check(e["key"]==self.log.key and e["pin"]==self.log.pin)
            rows=self.log.rows(e["pin"])
            self.rid=e["last"]
            self.last=0
            self.state="ready"
            self.online=self.workspace=False
            self.verbose=True
            self.report(e)
            say("Restored committed rows",len(rows),"session counters reset")
            if not self.quitting:
                self.send("observe")
            return
        if name=="closed":
            return True
        if name=="disconnected":
            self.busy=self.online=self.workspace=False
            self.state="disconnected" if e["recoverable"] and not e["uncertain"] else "held"
            say("Disconnected",e["reason"],"exit",e["exit"],"uncertain",e["uncertain"])
            if self.state=="held" or self.seq==2:
                self.failed=True
            if self.quitting and e["reason"]!="closed" and self.seq!=2:
                self.send("close")
            if self.quitting or self.seq==2:
                return
            self.prompt()
            return
        if name=="plan":
            self.waiting=False
            operation=e["operation"]
            role=self.catalog.get("routes",{}).get(operation,"answer") if self.role=="auto" else self.role
            say("Plan only", operation, role, self.catalog.get("roles",{}).get(role,"default model"))
            dependencies={"detailed":["online_research"],"research":["online_research"],
                "review":["git_workspace","project_context","build_evidence"],
                "log":["git_workspace"],"status":["git_workspace"],"lookup":["project_context"],
                "overview":["project_context"],"read":["local_files"],"list":["local_notes"],
                "search":["local_notes"],"failures":["build_evidence"],"summary":["build_evidence"]}
            for key in dependencies.get(operation,[]):
                say("Requires",key,self.readiness(key))
            if operation=="chat":
                say("No extension matched")
            if operation=="review":
                say("Optional evidence_integrity HELD. Checksums unverified.")
        elif name=="extensions":
            self.verbose=False
            check(e["store_id"]==hashlib.sha256(os.fsencode(os.path.normcase(self.log.store))).hexdigest())
            self.records=e["records"]
            if self.restore:
                self.restore=False
                self.restore_preferences()
            if not self.allowed("online_research"):
                self.online=False
            self.show_readiness()
            say("Effective",self.settings())
        elif name=="status":
            check(e["pin"]==self.log.pin)
            self.report(e)
        elif name=="diag":
            d=e["accounting"]
            say("Turn",d["request"],d["result"],d["model"],"committed",d["committed"])
            for step in d["operations"]:
                t=step["tokens"]
                say("Step",step["id"],step["operation"],step["result"],"calls",t["calls"],
                    "input",t["input"],"output",t["output"],t["provenance"],step.get("reason",""))
                for call in step["calls"]:
                    if "budget" in call:
                        say("Effective budget",call["budget"],"stop",call.get("stop"))
                    if "cuda" in call:
                        say("Verified CUDA",call["cuda"])
        elif name=="rejected":
            say("Refused",e["reason"])
            op=e.get("operation")
            if op in ("research","detailed"):
                say("Research",self.readiness("online_research"))
            elif op in ("log","status","review"):
                self.show_readiness()
            if self.busy and e["request"]==self.rid:
                return
            self.busy=False
            if self.quitting:
                self.send("close")
        else:
            check(self.busy and e["request"]==self.rid)
            if name in ("loading","accepted"):
                self.ticket=e["ticket"]
                say(name,e.get("model",""),"request",self.rid)
                self.stop()
            elif name=="loaded":
                self.ticket=None
                say("Loaded",e["model"])
            elif name=="planned":
                say("Planned",e["operation"],e["role"],e["model"])
            elif name=="negotiated":
                self.correlation=e["correlation"]
            elif name=="progress":
                say("Operation",e["step"],e["operation"],e["outcome"])
            elif name=="research":
                say("Research",e["status"])
                if e["status"]=="no_evidence":
                    say("Insufficient cited evidence. No answer committed.")
            elif name=="preview":
                self.preview+=e["text"]
                check(len(self.preview.encode())<=65536 and e["provisional"])
                if not SECRET.search(self.preview):
                    print("Preview |",display(e["text"]).replace("\n"," "),flush=True)
            elif name=="delivery":
                check(self.delivery is None and self.correlation==e["correlation"] and
                      self.accepted==e["ticket"] and e["text"].startswith(self.preview) and
                      hashlib.sha256(e["text"].encode()).hexdigest()==e["sha256"])
                self.delivery=e["text"]
                self.send("receipt",request=self.rid,ticket=self.accepted,
                          correlation=self.correlation,sha256=e["sha256"])
            elif name=="terminal":
                check(e["ticket"]==self.accepted and e["settled"] and e["acknowledged"] and self.correlation==e["correlation"] and
                      e["committed"]==(e["result"]=="completed"))
                if e["committed"]:
                    check(e["text"]==self.delivery)
                    self.log.commit(e)
                else:
                    check(e["pin"]==self.log.pin)
                self.last=self.rid
                say("Terminal",self.rid,e["result"],"committed",e["committed"],
                    "CancelAck",e["cancel_acks"],"diagnostic",e["diagnostic"])
                if "[partial:" in e["text"]:
                    say("Partial evidence")
                if e["text"] and e["text"]!=self.preview:
                    say("Final response")
                    result(e["text"])
                self.busy=False
                self.waiting=True
                if self.quitting:
                    self.send("close")
            elif name in ("transition_failed","transition_cancelled"):
                self.busy=False
                say(name,e["reason"])
                if e["state"]=="held":
                    self.state="held"
                    self.failed=True
                if self.quitting:
                    self.send("close")
                else:
                    self.prompt()
            elif name in ("stop_requested","settling"):
                say(name)
            else:
                raise ValueError("unexpected event")
            if name=="accepted":
                check(self.correlation==e["correlation"] and self.accepted is None)
                self.accepted=e["ticket"]
            return
        if not self.quitting:
            self.prompt()

    def run(self):
        say(HELP)
        self.interrupt=False
        def interrupt(*_):
            self.interrupt=True
        signal.signal(signal.SIGINT,interrupt)
        threading.Thread(target=self.read_events,daemon=True).start()
        threading.Thread(target=self.keyboard,daemon=True).start()
        while True:
            if self.interrupt:
                self.interrupt=False
                if self.busy:
                    self.command("/stop")
                else:
                    say("No active request. Use /quit to exit.")
            try:
                kind,value=self.inbox.get(timeout=.15)
            except queue.Empty:
                continue
            if kind=="lost":
                say("Transport lost. Last delivery may be uncertain. No automatic restart.")
                return 2
            if kind=="input":
                if not self.quitting:
                    self.command(value)
            elif self.event(value):
                return 2 if self.failed else 0


def lock_store(store):
    path=store/".operator-lock"
    check(not path.is_symlink())
    lock=path.open("a+b")
    if os.name=="nt":
        import msvcrt
        lock.seek(0)
        msvcrt.locking(lock.fileno(),msvcrt.LK_NBLCK,1)
    else:
        import fcntl
        fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
    return lock


def configure(store,args):
    state=store/"extensions"
    if args.workspace or args.enable:
        state.mkdir(mode=0o700,exist_ok=True)
    check(not state.is_symlink())
    if args.workspace:
        path=args.workspace
        check(not str(path).startswith("\\\\") and path.is_absolute() and path.is_dir()
              and path.resolve()==path and path not in (store,*store.parents)
              and not any(c in str(path) for c in "\r\n"))
        file=state/"workspace.txt"
        if file.exists():
            check(bounded(file,2049).decode().splitlines()==[str(path)])
        else:
            with file.open("x",encoding="utf-8",newline="\n") as out:
                out.write(str(path)+"\n")
    if args.enable:
        names=set(args.enable.split(","))
        check(names<=set(IDS))
        with (state/"extensions.txt").open("x",encoding="utf-8") as out:
            out.write("NSEXT1\n"+"".join(f"{k} {int(k in names)}\n" for k in IDS))
    file=state/"workspace.txt"
    if not file.exists():
        return False
    lines=bounded(file,2049).decode().splitlines()
    check(len(lines)==1 and not lines[0].startswith("\\\\"))
    path=Path(lines[0])
    return path.is_absolute() and path.is_dir() and path.resolve()==path and path not in (store,*store.parents)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("store",type=Path)
    p.add_argument("key")
    action=p.add_mutually_exclusive_group(required=True)
    action.add_argument("--start",type=Path,metavar="ENDPOINT")
    action.add_argument("--attach",nargs=2,type=int,metavar=("READ_FD","WRITE_FD"))
    p.add_argument("--model",type=Path)
    p.add_argument("--profile",choices=["granite","qwen4"])
    p.add_argument("--generation-ms")
    p.add_argument("--context")
    p.add_argument("--tokens")
    from resident import device_options
    device_options(p)
    p.add_argument("--catalog",type=Path)
    p.add_argument("--workspace",type=Path)
    p.add_argument("--enable",help="Create new extension state only, comma-separated IDs")
    p.add_argument("--pin")
    args=p.parse_args()
    if any(v is not None for v in (args.generation_ms,args.context,args.tokens)):
        check(args.start and args.generation_ms is not None)
        for v in (args.generation_ms,args.context,args.tokens):
            check(v is None or re.fullmatch("0|[1-9][0-9]{0,6}",v))
        check(1000<=int(args.generation_ms)<=3600000 and int(args.tokens or 0)<=8192)
        check(args.context is None or (256<=int(args.context)<=16384 and int(args.context)%256==0))
    check(re.fullmatch("[0-9a-f]{32}",args.key) and int(args.key,16))
    if args.start:
        check(args.model and args.profile and not any(str(p).startswith(("\\\\","//"))
              for p in (args.start,args.model,args.catalog) if p))
    check(not args.store.is_symlink() and not str(args.store).startswith("\\\\"))
    args.store.mkdir(mode=0o700,exist_ok=True)
    store=args.store.resolve()
    if os.name!="nt":
        check(store.stat().st_uid==os.getuid() and not store.stat().st_mode & 0o077)
    with lock_store(store):
        journal=Journal(store,args.key,args.pin)
        proc=None
        if args.attach:
            check(not any((args.model,args.profile,args.catalog,args.workspace,args.enable,args.gpu_layers,args.cuda_pci,args.pool_vram_mib)))
            check(all(fd>2 and stat.S_ISFIFO(os.fstat(fd).st_mode) for fd in args.attach))
        else:
            check(args.profile and args.model)
        bound=configure(store,args)
        if args.attach:
            reader,writer=os.fdopen(args.attach[0],"rb"),os.fdopen(args.attach[1],"wb")
            say("Attaching to existing private bridge")
        else:
            cmd=[sys.executable,"-B",Path(__file__).with_name("resident_client.py"),
                 args.start.resolve(),store,args.key,args.profile,args.model.resolve(),"--pin",journal.pin]
            cmd.extend(["--gpu-layers",str(args.gpu_layers)])
            if args.generation_ms is not None:
                cmd.extend(["--generation-ms",args.generation_ms,"--context",args.context or "2048",
                            "--tokens",args.tokens or "0"])
            if args.cuda_pci is not None:
                cmd.extend(["--cuda-pci",args.cuda_pci])
            if args.pool_vram_mib is not None:
                cmd.extend(["--pool-vram-mib",str(args.pool_vram_mib)])
            if args.catalog:
                cmd.extend(["--catalog",args.catalog])
            proc=subprocess.Popen(cmd,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,
                start_new_session=os.name!="nt",
                creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name=="nt" else 0)
            reader,writer=proc.stdout,proc.stdin
        try:
            console=Console(journal,reader,writer)
            console.bound=bound
            console.workspace_data=bounded(store/"extensions"/"workspace.txt",2049) if bound else None
            return console.run()
        finally:
            writer.close()
            if proc:
                proc.wait(timeout=135)
            reader.close()


if __name__=="__main__":
    try:
        sys.exit(main())
    except (ValueError, OSError, KeyError, TypeError, subprocess.SubprocessError, RuntimeError) as exc:
        sys.exit("Operator blocked: "+type(exc).__name__+
                 ". Check private store, lock, committed pin, permissions and matching binaries.")

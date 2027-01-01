"""Private, bounded resident accounting. No user text or paths are retained."""
from copy import deepcopy
from time import monotonic_ns

VERSION = "nanshe.diag/1"
OUTCOMES = {1: "completed", 2: "partial", 3: "refused", 4: "failed", 5: "cancelled"}


def totals(calls, complete=True):
    rows = list(calls)
    known = [r for r in rows if r.get("input") is not None]
    prompt = sum(r["input"] for r in known)
    output = sum(r["output"] for r in known)
    return dict(input=prompt, output=output, total=prompt + output,
                evaluated_min=sum(r["evaluated_min"] for r in known),
                sampled=sum(r["sampled"] for r in known), calls=len(rows),
                complete=complete and len(known) == len(rows) and all(r["complete"] for r in known),
                provenance="measured" if known else "unknown" if rows or not complete else "no_model")


class Accounting:
    def __init__(self, conversation, epoch, profile):
        self.meta = dict(contract=VERSION, scope="session", session=epoch, conversation=conversation,
                         model=profile + ":" + epoch, profile=profile, tokenizer="llama.cpp/model-vocab",
                         backend="cpu")
        self.turns = {}
        self.active = None
        self.resources = dict(rss_bytes=None, peak_bytes=None, sampled_at=None)
        self.serial = None

    def bind(self, spec, role, generation, decision, pool):
        self.meta.update(model=spec["id"], profile=spec["profile"], tokenizer=spec["tokenizer"],
                         role=role, generation=generation, admission=decision, pool_mib=pool)

    def start(self, request):
        if self.active or request in self.turns or len(self.turns) >= 16:
            raise ValueError("invalid accounting lifecycle")
        self.active = self.turns[request] = dict(self.meta, request=request, correlation=None, ticket=None,
            result="active", committed=False, operations=[], complete=False)
        self.seq = 0
        self.lost = self.ended = False
        self.started = monotonic_ns()

    def reconcile(self, snapshot):
        self.active["operations"] = []
        self.seq = 0
        self.lost = self.ended = False
        for row in snapshot.splitlines():
            self.event(row)

    def event(self, row):
        # A missing optional observation cannot invalidate inference or create an exact total.
        if self.lost:
            return
        try:
            self._record(row.split())
        except (ValueError, IndexError, KeyError, TypeError):
            self.lost = True

    def _record(self, fields):
        seq, name, *values = fields
        self.seq += 1
        if self.ended or int(seq) != self.seq or self.seq > 40:
            raise ValueError()
        ops = self.active["operations"]
        if name in ("route", "research", "list", "search", "draft", "answer", "synthesis","overview","lookup","read","status","log","summary","failures","show","detail","integrity"):
            if len(ops) >= 10:
                raise ValueError()
            deps = [op["id"] for op in ops if op["operation"] != "route"]
            if name == "summary" and deps:
                deps = deps[:1]
            elif name == "lookup" and deps:
                deps = deps[:1]
            elif name in ("detail","failures") and deps:
                deps = deps[-1:]
            ops.append(dict(depends_on=deps, id=len(ops)+1, operation=name, calls=[],
                            result="completed" if name == "route" else "active"))
        elif name == "result":
            size, ms, outcome, *notes = values
            if notes:
                if len(notes) != 1 or notes[0] not in ("missing","skipped","budget","unavailable"):
                    raise ValueError()
                ops[-1]["reason"] = notes[0]
            if outcome not in OUTCOMES.values():
                raise ValueError()
            ops[-1].update(result=outcome, evidence_bytes=int(size), duration_ms=int(ms))
        elif name == "begin":
            calls = ops[-1]["calls"]
            if len(calls) >= 5:
                raise ValueError()
            if calls:
                calls[-1]["retried"] = True
            calls.append(dict(id=len(calls)+1, model=self.meta["model"], tokenizer=self.meta["tokenizer"], result="active",
                              provisional=ops[-1]["operation"] == "draft", superseded=False,
                              retried=False, input=None, output=None, complete=False, provenance="unknown"))
            ops[-1]["result"] = "active"
        elif name == "budget":
            requested, context, output, room, resource, effective, step, wall, planned = map(int, values)
            call = ops[-1]["calls"][-1]
            if ("budget" in call or call["result"] != "active" or
                    not 256 <= context <= requested <= 16384 or context % 256 or requested % 256 or
                    not 0 <= output <= 8192 or not 0 <= resource <= 8192 or
                    not 0 < step <= effective <= min(room, output or 8192, resource or 8192) or
                    not room < context or not 1000 <= wall <= 3600000 or not 0 <= planned <= wall):
                raise ValueError()
            call["budget"] = dict(contract="nanshe.longform/1", requested_context=requested,
                context=context, requested_output=output, automatic=output == 0, available=room,
                resource_cap=resource or None, effective=effective, slice_tokens=step,
                generation_ms=wall, planned_ms=planned)
        elif name == "cuda":
            layers, key, weights, buffers, prefill, first, total = map(int, values)
            call = ops[-1]["calls"][-1]
            if ("cuda" in call or call["result"] != "active" or layers != self.meta["requested_layers"]
                    or key != self.meta["pci_key"] or not 0 < weights <= buffers or min(prefill, first, total) < 0):
                raise ValueError()
            # Core emits this record only after matching both observed layer counts.
            call["cuda"] = dict(prefill_layers=layers, decode_layers=layers, pci_key=key,
                                device_weight_bytes=weights, device_buffer_bytes=buffers,
                                prefill_ms=prefill, first_token_ms=first, total_ms=total)
        elif name == "call":
            n, evaluated, samples, out, uncertain, outcome, ms, stop = map(int, values)
            if min(n, evaluated, samples, out, ms) < 0 or evaluated > n or samples < out:
                raise ValueError()
            ops[-1]["calls"][-1].update(input=n or None, output=out, evaluated_min=evaluated,
                sampled=samples, total=n+out if n else None, complete=bool(n and not uncertain),
                provenance="measured" if n else "unknown", duration_ms=ms,
                result=OUTCOMES[outcome], stop=stop)
            ops[-1]["result"] = OUTCOMES[outcome]
        elif name == "superseded":
            ops[-1]["calls"][-1]["superseded"] = True
            ops[-1]["result"] = "superseded"
        elif name == "end":
            rss, peak = map(int, values)
            self.resources = dict(rss_bytes=rss or None, peak_bytes=peak or None,
                                  sampled_at=self.active["request"])
            self.ended = True
        else:
            raise ValueError()

    def finish(self, result, committed=False, serial=None):
        if self.active is None:
            return
        if serial is not None:
            self.serial = str(serial)
        t = self.active
        t.update(result=result, committed=committed, duration_ms=(monotonic_ns()-self.started)//1000000,
                 complete=self.ended and not self.lost and result != "disconnected")
        for op in t["operations"]:
            if op["result"] == "active":
                op["result"] = "unknown"
                t["complete"] = False
            for call in op["calls"]:
                if call["result"] == "active":
                    call["result"] = "unknown"
                call["committed"] = committed and not call["superseded"] and not call["retried"]
        self.active = None

    def detail(self, request):
        row = deepcopy(self.turns[request])
        for op in row["operations"]:
            if op["calls"]:
                op["duration_ms"] = sum(c.get("duration_ms", 0) for c in op["calls"])
            op["tokens"] = totals(op["calls"], op["result"] not in ("active", "unknown"))
        row["tokens"] = totals((c for op in row["operations"] for c in op["calls"]), row["complete"])
        row["complete"] = row["tokens"]["complete"]
        return dict(self.meta, **row)

    def status(self, resident):
        turns = [self.detail(i) for i in self.turns]
        combined = totals((c for t in turns for op in t["operations"] for c in op["calls"]),
                          all(t["complete"] for t in turns))
        groups = {}
        for t in turns:
            groups.setdefault(t["model"], []).append(t)
        groups.setdefault(self.meta["model"], [])
        by_model = {mid: totals((c for t in rows for op in t["operations"] for c in op["calls"]),
                                all(t["complete"] for t in rows)) for mid, rows in groups.items()}
        active = self.active
        return dict(self.meta, resident=resident, load_serial=self.serial, resources=self.resources,
                    active_request=active["request"] if active else None,
                    operation=active["operations"][-1]["operation"] if active and active["operations"] else None,
                    readiness="busy" if active else "ready" if resident else "offline",
                    tokens=combined, by_model=by_model,
                    by_turn=[dict(request=t["request"], model=t["model"], result=t["result"], tokens=t["tokens"]) for t in turns])

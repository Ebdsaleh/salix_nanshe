"""Trusted local configuration only. Client frames can name roles and IDs, never paths."""
import json
import os
import re
import subprocess
from pathlib import Path

VERSION = "nanshe.models/1"


def require(ok):
    if not ok:
        raise ValueError("invalid model catalog")


def identifier(value):
    return type(value) is str and re.fullmatch("[a-z][a-z0-9_-]{0,31}", value)


def identity(path):
    try:
        stat = path.stat()
        if path.is_file() and stat.st_size:
            return stat.st_dev, stat.st_ino, stat.st_size, stat.st_mtime_ns
    except OSError:
        pass
    return None


class Catalog:
    def __init__(self, args, unique):
        with args.catalog.open("rb") as source:
            data = source.read(16385)
        require(len(data) <= 16384)
        cfg = json.loads(data.decode("utf8"), object_pairs_hook=unique)
        require(type(cfg) is dict)
        self.routes = cfg.pop("routes", {})
        require(type(self.routes) is dict and set(self.routes) <= {"chat","list","search","research","inspect","overview","lookup","read","status","log","summary","failures","review","detailed"}
                and all(role in ("answer","analysis") for role in self.routes.values()))
        self.faults = {}
        require(set(cfg) == {"contract", "models", "roles", "pool_mib"})
        require(cfg["contract"] == VERSION and type(cfg["models"]) is list and 2 <= len(cfg["models"]) <= 8)
        self.pool = cfg["pool_mib"]
        require(type(self.pool) is int and 1 <= self.pool <= 1048576)
        require(args.pool_mib is None or args.pool_mib == self.pool)
        args.pool_mib = self.pool
        self.roles = cfg["roles"]
        require(type(self.roles) is dict and set(self.roles) == {"answer", "analysis"})
        self.entries, self.files = {}, {}
        self.current = self.target = None
        self.attempts = self.generation = 0
        self.pending = False
        for item in cfg["models"]:
            require(type(item) is dict and set(item) == {"id", "path", "profile", "roles", "enabled",
                                                          "backend", "min_ram_mib", "threads"})
            mid, profile = item["id"], item["profile"]
            require(identifier(mid) and mid not in self.entries and profile in ("granite", "qwen4"))
            require(type(item["enabled"]) is bool and item["backend"] in ("cpu", "cuda"))
            require(type(item["threads"]) is int and 1 <= item["threads"] <= 4)
            require(type(item["min_ram_mib"]) is int and 1 <= item["min_ram_mib"] <= 1048576)
            require(type(item["roles"]) is list and 1 <= len(item["roles"]) <= 2
                    and all(type(r) is str and r in self.roles for r in item["roles"]))
            name = item.pop("path")
            require(type(name) is str and 0 < len(name) <= 1024 and "\x00" not in name)
            path = Path(name)
            require(path.is_absolute() and path.suffix.lower() == ".gguf" and not str(path).startswith("\\\\"))
            self.files[mid] = (path, identity(path))
            self.entries[mid] = dict(item, format="gguf", tokenizer="llama.cpp/" + mid,
                                     loads=0, retirements=0, reuses=0, attempts=0)
        for role, mid in self.roles.items():
            require(identifier(mid) and mid in self.entries and role in self.entries[mid]["roles"])
        self.initial = self.roles["answer"]
        require(self.files[self.initial][0] == args.model and self.entries[self.initial]["profile"] == args.profile)
        require(self.reason(self.initial) is None)
        self.configure(args, self.initial)

    def reason(self, mid):
        spec = self.entries[mid]
        if mid in self.faults:
            return self.faults[mid]
        if not spec["enabled"]:
            return "model_disabled"
        if spec["backend"] != "cpu":
            return "backend_unavailable"
        path, pin = self.files[mid]
        if pin is None or identity(path) != pin:
            return "model_unavailable"
        if max(spec["min_ram_mib"] << 20, pin[2]) > self.pool << 20:
            return "ram_reservation"
        if spec["threads"] > (os.cpu_count() or 1):
            return "cpu_budget"
        return None

    @staticmethod
    def operation(exe, text, permissions):
        if not permissions:
            return "chat"
        result = subprocess.run([exe, "--resident-plan"], input=bytes([64 + (permissions & 31)]) + text.encode(),
                                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=5, check=True)
        name = result.stdout.strip().decode("ascii")
        require(name in ("chat","list","search","research","inspect","overview","lookup","read","status","log","summary","failures","review","detailed"))
        return name

    def select(self, selection):
        if type(selection) is not dict or set(selection) not in ({"role"}, {"role", "model"}):
            return None, "selection"
        role = selection["role"]
        if type(role) is not str or role not in self.roles:
            return None, "role"
        mid = selection.get("model", self.roles[role])
        if not identifier(mid) or mid not in self.entries:
            return None, "unknown_model"
        if role not in self.entries[mid]["roles"]:
            return None, "incompatible_model"
        return mid, self.reason(mid)

    def configure(self, args, mid):
        spec = self.entries[mid]
        args.model = self.files[mid][0]
        args.profile, args.threads = spec["profile"], spec["threads"]
        self.target = mid
        self.attempts += 1
        spec["attempts"] += 1

    def loaded(self):
        self.current, self.target = self.target, None
        self.generation += 1
        self.entries[self.current]["loads"] += 1

    def retired(self):
        if self.current:
            self.entries[self.current]["retirements"] += 1
            self.current = None

    def status(self):
        records = []
        for mid, spec in self.entries.items():
            reason = self.reason(mid)
            records.append(dict(spec, resident=mid == self.current, restriction=reason, available=reason is None))
        return dict(contract=VERSION, slots=1, pool_mib=self.pool, roles=self.roles, routes=self.routes,
                    resident=self.current, loading=self.target, generation=self.generation,
                    attempts=self.attempts, retirement_unconfirmed=self.pending,
                    models=records)

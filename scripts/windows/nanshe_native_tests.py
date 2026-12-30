"""Entrypoint tests. Real local Git, subprocesses and archives, simulated Windows tools."""

import json
import os
import shutil
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from nanshe_evidence_tests import INT, ROOT, WIN, commit, digest, git, launch

# Only the temporary copy gets this replacement hardware/tool boundary.
# No environment switch can simulate acceptance in the product.
ADAPTER = r"""
import gate_evidence
import types
scenario=os.environ["SCENARIO"]
desktop=lambda:Path(os.environ["TEST_DESKTOP"])
if scenario=="folder":
    def desktop():raise Missing("unavailable")
if scenario=="collision":
    gate_evidence.uuid.uuid4=lambda:types.SimpleNamespace(hex="0000000000")
if scenario=="sidecar":
    save=gate_evidence.write_new
    def fail_sidecar(path,data,rollback):
        if path.suffix==".sha256":raise OSError("sidecar failed")
        save(path,data,rollback)
    gate_evidence.write_new=fail_sidecar
if scenario=="disk":
    def bad(*a,**k):raise OSError("test disk error")
    gate_evidence.write_pair=bad
if scenario=="corrupt":
    original=gate_evidence.verify
    def damage(p,m):
        p.write_bytes(b"broken")
        return original(p,m)
    gate_evidence.verify=damage

def toolchain(g,meta):
    g.begin("toolchain","resolve MSVC")
    check(scenario!="missing","cl.exe unavailable")
    if scenario=="interrupt":raise KeyboardInterrupt
    meta["tools"]["scope"]="SIMULATION, never native"

which=shutil.which
shutil.which=lambda name,*a,**k:sys.executable if name=="cl.exe" else which(name,*a,**k)
real=NativeGate.run
def simulate(self,stage,*args,**opts):
    if args[0]=="git":return real(self,stage,*args,**opts)
    if stage=="configure":
        build=Path(args[args.index("-B")+1])
        build.mkdir()
        config=dict(CONFIG,CMAKE_GENERATOR="Ninja")
        if scenario=="wrong-config":config["NANSHE_CUDA_BUILD"]="ON"
        (build/"CMakeCache.txt").write_text("".join(k+":BOOL="+v+"\n" for k,v in config.items()))
        (build/"compile_commands.json").write_text(json.dumps([dict(file="Llama_Engine.cpp",command="cl.exe /W4 /WX -DNANSHE_WITH_CUDA=0")]))
    if stage=="build":
        if scenario=="compiler":
            return real(self,stage,sys.executable,"-c",
                'print("Llama_Engine.cpp(211): error C2220: warning treated as an error");print("Llama_Engine.cpp(211): warning C4127: conditional expression is constant");print("API_TOKEN=fixtureprivate");exit(1)')
        if scenario=="timeout":
            return real(self,stage,sys.executable,"-c","import time;time.sleep(4)",timeout=.1)
        assert "packet_pages" in args[args.index("--target")+1:]
        for name in args[args.index("--target")+1:]:
            if scenario=="missing-artifact" and name=="packet_pages":continue
            f=Path(args[2])/(name+(".dll" if name=="packet_resident" else ".exe"))
            f.write_bytes(b"MZ"+b"\0"*58+(64).to_bytes(4,"little")+b"PE\0\0"+(b"XX" if scenario=="wrong-arch" else b"\x64\x86"))
    if stage=="discovery":
        self.begin(stage,"ctest discovery")
        build=Path(args[2])
        src=ROOT/"integration/nsh2_sdp1"
        endpoint=build/"nanshe-packet.exe"
        witness=build/"packet_witness.exe"
        py=sys.executable
        cases={
            "vectors":[build/"packet_vectors.exe"],
            "pool":[build/"packet_pool.exe"],
            "research.pages":[build/"packet_pages.exe"],
            "golden":[py,"-B",src/"golden.py","--check"],
            "compiler":[py,"-I","-B",src/"compiler_guard.py",py],
            "windows.startup":[py,"-B",src/"startup_assets.py",witness,endpoint],
            "windows.resident":[py,"-B",src/"resident_demo.py",endpoint],
        }
        for group in "peer store restart stop negative loss crash research".split():
            cases["windows."+group]=[witness,endpoint,group]
        tests=[dict(name="sdp1."+name,config="Debug",command=list(map(str,argv))) for name,argv in cases.items()]
        pages=tests[2]
        if scenario=="empty":tests=[]
        if scenario=="missing-command":del pages["command"]
        if scenario=="bad-version":return json.dumps(dict(kind="ctestInfo",version=dict(major=2),tests=tests)).encode()
        if scenario=="bad-config":pages["config"]="Release"
        if scenario=="string-command":pages["command"]=pages["command"][0]
        if scenario=="empty-command":pages["command"]=[]
        if scenario=="wrong-command":pages["command"]=tests[1]["command"]
        if scenario=="missing-argument":tests[-1]["command"].pop()
        if scenario=="disabled":pages["properties"]=[dict(name="DISABLED",value=True)]
        if scenario=="duplicate-name":tests[-1]["name"]=tests[0]["name"]
        return json.dumps(dict(kind="ctestInfo",version=dict(major=1,minor=0),tests=tests)).encode()
    if stage=="ctest":
        report=Path(args[-1])
        names=sorted(CASES)
        if scenario=="duplicate":names[-1]=names[0]
        tests="".join(f'<testcase name="{name}" status="run"/>' for name in names)
        if scenario=="skip":tests=tests.replace('status="run"','status="notrun"',1)
        report.write_text(f'<testsuite tests="{len(names)}" failures="0" disabled="0" skipped="0">'+tests+'</testsuite>')
        if scenario=="drift":(ROOT/"new-source.txt").write_text("preserve")
        if scenario=="test":
            report.write_text("<testsuite><testcase><failure/></testcase></testsuite>")
            return real(self,stage,sys.executable,"-c",'print("sdp1.windows.peer ...***Failed");exit(8)')
    return real(self,stage,sys.executable,"-c","print('test tool')")
NativeGate.run=simulate
"""


class NativeLauncher(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="Native evidence (local) ")
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name).resolve()
        self.dest = self.home / "Known Desktop"
        self.dest.mkdir()
        self.repo = self.home / "Nanshe project"
        self.repo.mkdir()
        git(self.repo, "init", "-q", "-b", "test")
        for p in [
            Path("nanshe.bat"),
            WIN / "nanshe.bat",
            WIN / "nanshe_evidence.py",
            WIN / "nanshe_evidence_inputs.py",
            WIN / "nanshe_native.py",
            WIN / "nanshe_backend_evidence.py",
            WIN / "nanshe_model_profiles.py",
            WIN / "nanshe_cuda_root.py",
            WIN / "nanshe_cuda_smoke.py",
            *(
                INT / (name + ".py")
                for name in (
                    "golden", "compiler_guard", "resident_demo", "resident_native", "startup_assets",
                    "qualify_b03",
                    "b03_sources",
                    "b03_desktop",
                    "eridu",
                    "gate_diagnostics",
                    "gate_evidence",
                    "gate_privacy",
                )
            ),
        ]:
            (self.repo / p).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / p, self.repo / p)
        self.env = {
            k: v for k, v in os.environ.items() if not k.upper().startswith(("NANSHE", "GIT_", "VCCC"))
        }
        self.env.update(
            TEMP=str(self.home),
            TMP=str(self.home),
            TMPDIR=str(self.home),
            TEST_DESKTOP=str(self.dest),
            API_TOKEN="fixtureprivate",
        )
        driver = self.repo / WIN / "nanshe_native.py"
        source = driver.read_text()
        pos = source.index("if __name__")
        driver.write_text(source[:pos] + ADAPTER + "\n" + source[pos:])
        self.pin = commit(self.repo)

    def run_case(self, case, expected, *args, direct=False):
        self.env["SCENARIO"] = case
        rc, out = launch(
            self.repo,
            WIN / "nanshe.bat" if direct else Path("nanshe.bat"),
            ["evidence", *args],
            self.env,
        )
        self.assertEqual(rc, expected, out)
        result = {0: "PASS", 1: "RED", 2: "BLOCKED", 130: "RED"}[expected]
        self.assertIn("NANSHE EVIDENCE " + result, out)
        self.assertNotIn("fixtureprivate", out)
        self.assertEqual(git(self.repo, "rev-parse", "HEAD"), self.pin)
        if case in {"disk", "corrupt", "sidecar"}:
            self.assertNotIn("Attach only", out)
            self.assertNotIn("Verified ZIP:", out)
            return out
        p = Path(out.split("Verified ZIP: ")[1].splitlines()[0])
        side = Path(str(p) + ".sha256")
        self.assertIn(str(side), out)
        self.assertIn("Attach only the ZIP", out)
        self.assertEqual(p.parent == self.dest, case not in ("folder", "collision"))
        self.assertEqual(side.read_bytes(), f"{digest(p.read_bytes())}  {p.name}\n".encode("ascii"))
        with zipfile.ZipFile(p) as z:
            self.assertIsNone(z.testzip())
            m = json.loads(z.comment)
            self.assertEqual(m["format"], "Nanshe-native-evidence-v1")
            self.assertEqual(set(z.namelist()), set(m["files"]))
            for name in z.namelist():
                data = z.read(name)
                self.assertEqual(m["files"][name], {"sha256": digest(data), "bytes": len(data)})
                self.assertNotIn(b"fixtureprivate", data)
            self.info = json.loads(z.read("native.json"))
            self.assertEqual(self.info["status"], result)
            self.assertEqual(self.info["preflight"]["head"], self.pin)
            self.assertEqual(self.info["postflight"]["tree"], git(self.repo, "rev-parse", "HEAD^{tree}"))
            if case == "test" or expected == 0:
                self.assertIn("ctest.xml", z.namelist())
        return out

    def test_resident_requires_explicit_local_model(self):
        self.env["NANSHE_EVIDENCE_PROFILE"] = "resident"
        self.env["NANSHE_QWEN4_MODEL"] = "invalid"
        self.run_case("success", 0)
        self.assertNotIn("resident", self.info)
        self.run_case("success", 2, "Resident")
        self.assertIn("PASS 15/15", self.info["rows"]["Native compile / CTest"])
        self.assertEqual(self.info["resident"]["result"], "NOT_RUN")
        self.run_case("success", 2, "resident", "extra")
        self.assertNotIn("resident", self.info)

    def test_resident_observer(self):
        sys.path.insert(0, str(ROOT / INT))
        from resident_native import observation
        from gate_diagnostics import Refusal
        marker = "CORAL-0123ABCD"
        first = dict(backend="cuda", session="s", origin="a", ticket="1", pin="a", stop=1,
                     committed=True, acknowledged=True, settled=True, load_serial="1", unloads=0)
        second = dict(first, ticket="2", pin="b", text=marker)
        start = dict(pid=42, fixture=False, marker=marker)
        end = dict(pid=42, exact=True, marker=marker, observer="nanshe.recall/1", tickets=["1","2"])
        def transcript(**changes):
            return b"\n".join(json.dumps(row).encode() for row in
                [start, dict(terminal=first), dict(terminal=dict(second, **changes)), end])
        self.assertEqual(observation(transcript()), end)
        for change in (dict(text="wrong"), dict(origin="b"), dict(backend="cpu"),
                       dict(acknowledged=False), dict(load_serial="2"), dict(pin="a")):
            with self.assertRaises(Refusal):
                observation(transcript(**change))
        start["fixture"] = True
        with self.assertRaises(Refusal):
            observation(transcript())

    def test_backend_explicit_only(self):
        self.env["NANSHE_EVIDENCE_PROFILE"] = "backend"
        self.env["NANSHE_GRANITE_MODEL"] = "invalid"
        self.run_case("success", 0)
        self.assertNotIn("backend", self.info)
        self.run_case("success", 2, "BaCkEnD")
        self.assertEqual(self.info["rows"]["cpu-model"], "BLOCKED")
        self.assertIn("PASS 15/15", self.info["rows"]["Native compile / CTest"])
        self.assertEqual(self.info["rows"]["C2-granite"], "NOT_RUN")
        self.run_case("success", 2, "backend", "extra")
        self.assertNotIn("backend", self.info)

    def test_backend_preflight_and_drift(self):
        self.env["NANSHE_GRANITE_MODEL"] = "invalid"
        self.run_case("drift", 1, "backend")
        self.assertTrue(self.info["postflight"]["dirty"])
        self.run_case("dirty", 2, "backend")
        self.assertNotIn("backend", self.info)
        git(self.repo, "branch", "-m", "elsewhere")
        self.run_case("wrong", 2, "backend")
        self.assertNotIn("backend", self.info)

    def test_backend_sidecar_failure(self):
        self.run_case("sidecar", 1, "backend")
        self.assertFalse(list(self.dest.iterdir()))

    def test_both_commands_and_no_weights(self):
        self.run_case("success", 0, self.pin)
        old = {p: p.read_bytes() for p in self.dest.iterdir()}
        out = self.run_case("success", 0, direct=True)
        self.assertIn("NOT_RUN", out)
        self.assertIn("PASS 15/15", out)
        self.assertEqual(len(list(self.dest.iterdir())), 4)
        for p, data in old.items():
            self.assertEqual(p.read_bytes(), data)

        self.assertEqual(len(self.info["verified_commands"]), 15)
        self.assertIn("packet_pages.exe", self.info["artifacts"])

    def test_command_contract(self):
        for case in ("missing-command", "empty-command", "wrong-command", "missing-argument",
                     "disabled", "duplicate-name", "bad-version", "bad-config", "string-command"):
            with self.subTest(case=case):
                out = self.run_case(case, 1)
                self.assertIn("stage=discovery", out)
                if case=="missing-command":
                    self.assertIn("sdp1.research.pages", out)
                self.assertNotIn("ctest", [c["stage"] for c in self.info["commands"]])

    def test_refusals(self):
        for args in (["0" * 40], ["bogus"], [self.pin, "extra"]):
            self.assertIn("stage=preflight", self.run_case("wrong", 2, *args))
        self.assertIn("stage=toolchain", self.run_case("missing", 2))
        git(self.repo, "branch", "-m", "elsewhere")
        self.assertIn("stage=preflight", self.run_case("wrong", 2))
        git(self.repo, "branch", "-m", "test")
        (self.repo / "untracked").write_text("stay")
        self.assertIn("not clean", self.run_case("dirty", 2))
        self.assertEqual((self.repo / "untracked").read_text(), "stay")

    def test_compiler_and_test_red(self):
        out = self.run_case("compiler", 1)
        self.assertIn("Llama_Engine.cpp(211) C4127", out)
        self.assertIn("stage=build exit=1", out)
        self.assertIn("stage=ctest exit=8", self.run_case("test", 1, direct=True))

    def test_inventory_and_postflight(self):
        for case, stage in (
            ("wrong-config", "configuration-check"),
            ("wrong-arch", "artifact-check"),
            ("missing-artifact", "artifact-check"),
            ("empty", "discovery"),
            ("duplicate", "test-integrity"),
            ("skip", "test-integrity"),
            ("drift", "postflight"),
        ):
            self.assertIn("stage=" + stage, self.run_case(case, 1))
        self.assertEqual((self.repo / "new-source.txt").read_text(), "preserve")

    def test_interruption_and_timeout(self):
        self.assertIn("exit=timeout", self.run_case("timeout", 1))
        self.assertIn("exit=interrupted", self.run_case("interrupt", 130))

    def test_no_false_delivery(self):
        self.run_case("folder", 2)
        self.run_case("disk", 1)
        self.run_case("corrupt", 1)
        old = self.dest / f"Nanshe-Native-{self.pin[:7]}-0000000000.zip"
        old.write_bytes(b"owner archive")
        self.run_case("collision", 1)
        self.assertEqual(old.read_bytes(), b"owner archive")


if __name__ == "__main__":
    print(
        "Entrypoints:",
        "Windows cmd" if os.name == "nt" else "Linux batch trace",
        "with simulated MSVC, CTest and Known Folder",
        flush=True,
    )
    unittest.main(verbosity=2)

"""Run the attended fixture in the layout required by VCCC NativeInstanceEvidence."""

import os
import re
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path

import b03_sources as source
from gate_diagnostics import require
from gate_evidence import sha

GUI = "VirtualCompanyCommandCentre.exe"
CHILD = "nanshe-packet.exe"


def deploy(g, work, products):
    # The paired CMake build is out of tree. VCCC walks up three levels
    # from its executable to find its archive tooling and source provenance.
    runtime = work / "gui"
    source.stage(g, work / "v", runtime, source.VCCC, "VCCC-runtime")
    g.begin("gui-layout", "deploy paired GUI and endpoint to private runtime")
    for name in ("archive_logs.cmake", "publish_latest.cmake"):
        require(
            (runtime / "scripts/windows" / name).is_file(), "missing VCCC publisher"
        )
    folder = runtime / "bin/Release"
    folder.mkdir(parents=True)
    for name in (GUI, CHILD):
        src, dst = products / name, folder / name
        with src.open("rb") as binary, dst.open("xb") as target:
            shutil.copyfileobj(binary, target)
    check_pair(g, folder)
    return folder


def check_pair(g, folder):
    for name in (GUI, CHILD):
        file = folder / name
        require(
            source.local(file)
            and file.is_file()
            and sha(file.read_bytes()) == g.meta["binary_sha256"][name],
            "installed binary differs from build",
        )


def spawn(folder, env, out, err):
    return subprocess.Popen(
        [folder / GUI, "--b02-fixture"],
        cwd=folder,
        env=env,
        stdin=subprocess.DEVNULL,
        stdout=out,
        stderr=err,
        shell=False,
    )


def inspect_instance(g, outbox, pid):
    archives = list(outbox.glob("VCCC-EVIDENCE-*.zip"))
    require(len(archives) == 1, "missing or duplicate VCCC instance evidence")
    archive = archives[0]
    side = Path(str(archive) + ".sha256")
    label = archive.stem[len("VCCC-EVIDENCE-") :]
    require(
        re.fullmatch(r"VCCC-\d{8}-\d{6}-[a-f0-9]{6}", label)
        and source.local(archive)
        and source.local(side)
        and archive.stat().st_size < 16 << 20
        and side.stat().st_size < 200,
        "invalid VCCC instance evidence",
    )
    digest = sha(archive.read_bytes())
    require(
        side.read_bytes() == (digest + "  " + archive.name + "\n").encode(),
        "invalid VCCC instance checksum",
    )
    with zipfile.ZipFile(archive) as z:
        names = {
            label + "/" + k
            for k in ("session-events.txt", "session-exit.txt", "manifest.txt")
        }
        require(
            len(z.infolist()) == 3
            and set(z.namelist()) == names
            and all(i.file_size < 8 << 20 for i in z.infolist())
            and not z.testzip(),
            "invalid GUI instance members",
        )
        manifest = z.read(label + "/manifest.txt").decode().splitlines()
        require(
            "outcome=RUN_EXIT" in manifest
            and "source_head=" + source.VCCC[0] in manifest
            and "run_id=" + label in manifest,
            "GUI instance source or outcome mismatch",
        )
        exit_log = z.read(label + "/session-exit.txt")
        events = z.read(label + "/session-events.txt")
        require(
            exit_log.decode().splitlines()
            == ["exit_code=0", f"pid={pid}", "run_id=" + label]
            and events.splitlines()[1:2] == [f"pid={pid}".encode()]
            and b"runtime-shutdown-complete" in events,
            "GUI instance shutdown mismatch",
        )
        for name, raw in (
            ("session-events.txt", events),
            ("session-exit.txt", exit_log),
        ):
            g.output(name, raw)
    g.meta["gui_instance_sha256"] = digest


def retain_partial(g, runtime):
    """Keep safe partial instance diagnostics on failures without treating them as a receipt."""
    logs = runtime / "build/logs"
    if not source.local(logs) or not logs.is_dir():
        return
    for folder in logs.iterdir():
        if not re.fullmatch(r"VCCC-[0-9]{8}-[0-9]{6}-[a-f0-9]{6}", folder.name):
            continue
        for name in ("session-events.txt", "session-exit.txt"):
            item = folder / name
            if source.local(item) and item.is_file() and item.stat().st_nlink == 1:
                with item.open("rb") as stream:
                    g.output("unverified " + name, stream.read(8 << 20))


def attended(g, work, products):
    try:
        _attended(g, work, products)
    finally:
        if g.meta["stages"]["receipt"] != "PASS" and "gui_pid" in g.meta:
            try:
                retain_partial(g, work / "gui")
            except OSError:
                print("Partial instance logs unavailable")


def _attended(g, work, products):
    folder = deploy(g, work, products)
    # The legacy GUI retires earlier VCCC ZIPs at its destination. It must
    # never see the actual Desktop or an inherited parent run identifier.
    outbox = work / "instance"
    outbox.mkdir()
    env = dict(os.environ, VCCC_ARCHIVE_DIR=str(outbox))
    env.pop("VCCC_RUN_ID", None)
    require(not list(folder.glob("receipt-*")), "stale desktop receipt")
    print(
        "B03 desktop (30 minutes). In Nanshe SDP1 send a short offline fact, then a recall question "
        "in the same conversation. Wait for each snapshot confirmation. Use Exit, including from the tray.",
        file=g.console,
        flush=True,
    )
    g.begin("gui", GUI + " --b02-fixture")
    print("> [gui]", g.command)
    proc = None
    g.exit = "not-started"
    with tempfile.TemporaryFile() as out, tempfile.TemporaryFile() as err:
        try:
            proc = spawn(folder, env, out, err)
            g.meta["gui_pid"] = proc.pid
            g.exit = proc.wait(timeout=1800)
            require(
                g.exit == 0,
                {
                    5: "VCCC instance evidence failed to start",
                    6: "VCCC failed to finalize its instance evidence",
                    7: "VCCC rejected the endpoint or private fixture store",
                    8: "VCCC failed to write its PID-bound receipt",
                }.get(g.exit, "VCCC desktop did not exit cleanly"),
            )
        except (subprocess.TimeoutExpired, KeyboardInterrupt) as error:
            g.exit = (
                "timeout"
                if isinstance(error, subprocess.TimeoutExpired)
                else "interrupted"
            )
            raise
        finally:
            if proc is not None and proc.poll() is None:
                # Never kill an attended process or remove its working files.
                g.keep_work = True
                print(
                    "GUI retirement unverified. Workspace retained. No retry.",
                    file=g.console,
                )
            g.executions.append({"stage": "gui", "command": g.command, "exit": g.exit})
            print("< [gui] exit=", g.exit)
            for stream, handle in (("stdout", out), ("stderr", err)):
                handle.seek(0)
                g.output(stream, handle.read())
    g.mark("gui")
    g.begin("receipt", "verify PID-bound desktop recall, instance and shutdown")
    receipt = folder / f"receipt-{proc.pid}.txt"
    require(
        list(folder.glob("receipt-*")) == [receipt]
        and source.local(receipt)
        and receipt.is_file()
        and receipt.stat().st_nlink == 1
        and receipt.stat().st_size <= 64,
        "missing or ambiguous desktop receipt. Exit any earlier VCCC instance before the witness",
    )
    data = receipt.read_bytes()
    require(
        re.fullmatch(rb"[0-9]{1,4}( [0-9]{1,4}){4}\n", data),
        "malformed desktop receipt",
    )
    g.files["gui-receipt.txt"] = data
    # Same contract as the pinned VCCC accept.gui_receipt, including its output spelling.
    committed, supplied, cancelled, cited, uncertain = map(int, data.split())
    require(
        0 < supplied < committed and cited <= committed and uncertain == 0,
        "need two confirmed sends, prior context and no uncertain receipts",
    )
    g.meta["gui_counts"] = (
        f"committed={committed} supplied={supplied} cancelled={cancelled} cited={cited}"
    )
    print("GUI receipts", g.meta["gui_counts"])
    inspect_instance(g, outbox, proc.pid)
    check_pair(g, folder)
    source.check(g, "GUI-source-postflight", work / "gui", *source.VCCC)
    g.mark("receipt")

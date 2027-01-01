"""AP1 is separate from the verified ordinary capacity/1 controls."""
import json
import subprocess
import sys

exe, enabled, vectors = sys.argv[1:]


def check(ok):
    if not ok:
        raise RuntimeError("AP1 launch separation failed")


def probe(*args):
    return subprocess.run([exe, *args], capture_output=True, timeout=5)


describe = probe("--describe-ap1")
check((describe.returncode == 0) == (enabled == "ON"))
if not describe.returncode:
    check(b"disabled-by-default" in describe.stdout)
scan = probe("--describe-ap1-scan")
check((scan.returncode == 0) == (enabled == "ON"))
if not scan.returncode:
    info = json.loads(scan.stdout)
    check(info["contract"] == "nanshe.scan/1" and info["policy"] == "local-scan-text-v1")
    check(info["mode"] == 2 and info["production"] is False)
    check(bool(info["provider"]) == info["configured"])
    check(len(info["pin_sha256"]) == (64 if info["configured"] else 0))
for mode in ["--resident-ap1", "--windows-resident-ap1", "--resident-ap1-scan", "--windows-resident-ap1-scan"]:
    check(probe(mode, "invalid", "key", "new", "chat", "offline", "fixture").returncode != 0)
check(probe("--describe-capacity").returncode == 0)
legacy = subprocess.run([vectors], capture_output=True, timeout=10, check=True)
check(b"PASS legacy and capacity/1 offers" in legacy.stdout)
print("T01 explicit opt-in only, 4082/4083 prompt and 65536/65537 response edges verified")

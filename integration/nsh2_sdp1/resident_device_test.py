"""CPU-only developer check. Do not use a CUDA executable here."""
import ctypes
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest.mock import Mock, patch

from accounting import Accounting
from resident import device_key, validate_backend
from resident_client import discover
from tiny_model import write
from win_resident import WindowsPort
from witness import check


def refuse(fn, *args):
    try:
        fn(*args)
    except ValueError:
        return
    raise AssertionError(args)


exe = Path(sys.argv[1]).resolve()
pci = "00000000:01:00.0"
check(device_key(pci) == device_key("0000:01:00.0") == 257)
for invalid in ("0", "", "0000:01:20.0", "0000:01:01.8", "ffff:ff:1f.7"):
    refuse(device_key, invalid)
validate_backend(2, 1, 12)
validate_backend(3, 5, 12)
for args in ((1, 1, 12), (3, 1, 12), (2, 1, 0), (1, 2, 12)):
    refuse(validate_backend, *args)
print("PASS PCI parsing, Final provenance and cancellation policy")
book = Accounting("a"*32, "b"*32, "qwen4")
book.meta.update(backend="cuda", requested_layers=12, pci_key=257)
book.start(1)
rows = "1 answer\n2 begin\n3 cuda 12 257 100 120 1 2 3\n4 call 10 10 4 3 0 1 3 1\n5 end 1 2"
book.reconcile(rows)
check(book.ended and not book.lost and book.active["operations"][0]["calls"][0]["cuda"]["decode_layers"] == 12)
book.reconcile(rows.replace("257", "258"))
check(book.lost)
print("PASS synthetic CUDA accounting replay and PCI mismatch")
with TemporaryDirectory() as tmp:
    home = Path(tmp)
    model = home / "tiny.gguf"
    write(model, "qwen2")
    args = SimpleNamespace(endpoint=exe, store=home/"private", model=model, key="a"*32,
                           pin="new", profile="qwen4", threads=2, tokens=0, pool_mib=None,
                           gpu_layers=12, cuda_key=257, pool_vram_mib=4096)
    for layers, defer in ((12, False), (12, True), (0, False), (0, True)):
        args.gpu_layers, args.transition = layers, defer
        dll = Mock()
        fn = dll.resident_cuda if layers else (dll.resident_begin if defer else dll.resident_start)
        fn.return_value = 0
        with patch.object(ctypes, "CDLL", return_value=dll):
            WindowsPort(args)
        params = fn.call_args.args
        check(len(params) == len(fn.argtypes) == (15 if layers else 11))
        check(params[6:10] == (True, 2, 0, 0))
        if layers:
            check(params[10:14] == (12, 257, 4096, int(defer)))
    print("PASS simulated Windows ABI, synchronous and deferred CPU/CUDA")
    check(discover(exe, "qwen4")["backend"] == "cpu")
    refuse(discover, exe, "qwen4", 1, pci)
    command = [sys.executable, "-B", Path(__file__).with_name("resident.py"), exe,
               args.store, args.key, "qwen4", model]
    for tail in (["--gpu-layers", "12"], ["--cuda-pci", pci], ["--pool-vram-mib", "200"],
                 ["--gpu-layers", "129", "--cuda-pci", pci], ["--gpu-layers", "1", "--cuda-pci", pci]):
        r = subprocess.run(command + tail, input=b"", capture_output=True, timeout=20)
        print(tail, r.returncode, r.stdout.decode().strip())
        check(r.returncode == 2 and b'"ready"' not in r.stdout)
    check(b'"code": 48' in r.stdout and not list(args.store.glob("*.sdp")))
    print("PASS real CPU-only resident rejects GPU before ready and history")

"""Optional resident-only real-model stage of the existing offline Windows gate."""
import json
import os
from pathlib import Path
import re
import sys

from gate_diagnostics import require
from nanshe_evidence import check


def qualify(r, work, root, digest, verify_pe):
    from nanshe_cuda_root import selected_root, setting_file
    from nanshe_model_profiles import ConfigurationError, resolve

    g = r.gate
    info = r.meta["resident"] = {"observer": "nanshe.recall/1", "result": "NOT_RUN"}
    r.rows["Native scope"] += " + Release CUDA resident exact recall"
    r.rows["Trained model / CUDA / VCCC"] = "Qwen4 CUDA pending, GUI NOT_RUN"
    try:
        model = Path(resolve("qwen4", None, os.environ)[0])
        selection = selected_root(os.environ, setting_file(os.environ))
    except (ConfigurationError, OSError, ValueError, RuntimeError, SystemExit):
        check(False, "Need configured Qwen4 GGUF and CUDA toolkit")
    check(model.is_absolute() and model.is_file() and selection, "Need local model and CUDA")
    from resident import device_key
    toolkit = Path(selection[1])
    nvcc = toolkit / "bin/nvcc.exe"
    check(nvcc.is_file(), "nvcc unavailable")
    os.environ["PATH"] = str(nvcc.parent) + os.pathsep + os.environ["PATH"]
    check(b"release 12." in g.run("resident-toolkit", nvcc, "--version", timeout=15), "CUDA 12.x required")
    raw = g.run("resident-device", "nvidia-smi", "--query-gpu=name,uuid,pci.bus_id,memory.free,driver_version",
                "--format=csv,noheader,nounits", timeout=15, quiet=True)
    cards = [[x.strip() for x in line.split(",")] for line in raw.decode().splitlines()
             if "RTX 2080 SUPER" in line.upper()]
    check(len(cards) == 1 and len(cards[0]) == 5, "Need a unique RTX 2080 SUPER")
    name, uuid, pci, free, driver = cards[0]
    check(re.fullmatch(r"GPU-[0-9a-fA-F-]+", uuid) and free.isdigit() and int(free), "Invalid device")
    os.environ["CUDA_VISIBLE_DEVICES"] = uuid
    info.update(device=name, pci=pci, pci_key=device_key(pci), free_mib=int(free), driver=driver,
                model_sha256=digest(model), layers=12)
    check(info["model_sha256"] == "fd3761cda0340df4d970f29dd72e7ef4d7b92ee6f891a3ec0bca592d2000fb75",
          "Qwen4 differs from the qualified VCCC workload")
    src = root / "integration/nsh2_sdp1"
    build = work / "resident-cuda"
    g.run("resident-configure", "cmake", "-S", src, "-B", build, "-G", "Ninja",
          "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=cl", "-DCMAKE_CXX_COMPILER=cl",
          "-DNANSHE_ENABLE_LLAMA=ON", "-DNANSHE_CUDA_BUILD=ON", "-DGGML_CUDA=ON",
          "-DCMAKE_CUDA_ARCHITECTURES=75", "-DCUDAToolkit_ROOT="+str(toolkit),
          "-DCMAKE_CUDA_COMPILER="+str(nvcc), "-DNANSHE_ENABLE_PDFIUM=OFF",
          "-DFETCHCONTENT_FULLY_DISCONNECTED=ON", "-DB02_ERIDU=ON",
          "-DPython3_EXECUTABLE="+sys.executable, timeout=300)
    g.run("resident-build", "cmake", "--build", build, "--parallel", "2", "--target",
          "nanshe-packet", "packet_resident", timeout=5400)
    exe = build / "nanshe-packet.exe"
    bins = [exe, build / "packet_resident.dll"]
    for path in bins:
        verify_pe(path)
    info["binaries"] = {path.name: digest(path) for path in bins}
    info["result"] = "UNCONFIRMED"
    try:
        raw = g.run("resident-pair", sys.executable, "-B", src / "resident_pair.py", exe,
                    "--model", model, "--cuda-pci", pci, timeout=690)
        require(len(raw) <= 512 * 1024, "oversize resident witness")
        r.files["resident-pair.txt"] = raw
        info["observation"] = observation(raw)
    finally:
        try:
            info["unchanged"] = (digest(model) == info["model_sha256"] and
                                 all(digest(path) == info["binaries"][path.name] for path in bins))
        except OSError:
            info["unchanged"] = False
        if not info["unchanged"]:
            r.problem("RED", "resident-postflight", "model or binary changed or inaccessible")
    if not info["unchanged"]:
        return
    info["result"] = "PASS_TRANSPORT_AND_RECALL_CODE_REVIEW_PENDING"
    r.rows["Trained model / CUDA / VCCC"] = info["result"] + ", GUI NOT_RUN"


def observation(raw):
    rows = [json.loads(line) for line in raw.splitlines() if line.startswith(b"{")]
    require(len(rows) == 4, "incomplete resident observations")
    start, first, second, end = rows
    a, b = first["terminal"], second["terminal"]
    require(start["fixture"] is False and re.fullmatch("CORAL-[0-9A-F]{8}", start["marker"]) and
            end["observer"] == "nanshe.recall/1" and end["exact"] is True and
            start["pid"] == end["pid"] and start["marker"] == end["marker"] == b["text"].strip() and
            a["session"] == b["session"] and a["origin"] == b["origin"] and
            a["ticket"] != b["ticket"] and end["tickets"] == [a["ticket"], b["ticket"]] and
            a["pin"] != b["pin"] and all(t["backend"] == "cuda" and t["stop"] == 1 and
            t["committed"] and t["acknowledged"] and t["settled"] and t["load_serial"] == "1"
            and not t["unloads"] for t in (a,b)), "unverified resident recall")
    return end

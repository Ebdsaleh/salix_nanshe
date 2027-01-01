"""Explicit Windows CUDA end-to-end validation. Only synthetic parser tests run in CTest.

The live mode requires owner-supplied GGUF and source root; launches a
bounded local-only Nanshe child, sends two NSH1 frames and retains original
stdout/stderr privately. It never downloads models or modifies CUDA settings.
"""
from __future__ import annotations
import ctypes
import hashlib
import os
from pathlib import Path
import re
import secrets
import subprocess
import sys
import time

READY = b"NSH1 local same-user Windows pipe"
OFFLOAD = re.compile(rb"offloaded\s+(\d+)/(\d+)\s+layers\s+to\s+GPU",re.I)
TOKE = re.compile(rb"generated_tokens_per_second=([0-9]+(?:\.[0-9]+)?)")

def digest(path: Path) -> str:
    h=hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda:stream.read(1024*1024),b""):
            h.update(block)
    return h.hexdigest()

def parsed_offload(data: bytes) -> tuple[int,int] | None:
    match=OFFLOAD.search(data)
    return (int(match[1]),int(match[2])) if match else None

def permitted_reply(data: bytes) -> bool:
    return bool(data.strip()) and not any(marker in data for marker in (
        b"SYNTHETIC TEST ONLY",b"DEV TEST echo",b"MOCK selected",b"Error: "))

def wait_pipe(name: str, process: subprocess.Popen[bytes]) -> bool:
    kernel=ctypes.WinDLL("kernel32",use_last_error=True)
    function=kernel.WaitNamedPipeW
    function.argtypes=[ctypes.c_wchar_p,ctypes.c_uint32]
    function.restype=ctypes.c_int
    until=time.monotonic()+240
    while time.monotonic()<until:
        if function(name,200):return True
        if process.poll() is not None:return False
        time.sleep(.1)
    return False

def self_test() -> int:
    assert parsed_offload(b"llama_model_load: offloaded 12/25 layers to GPU")==(12,25)
    assert parsed_offload(b"no CUDA model was loaded") is None
    assert not permitted_reply(b"SYNTHETIC TEST ONLY: hello")
    assert not permitted_reply(b"Error: Engine not ready.")
    assert permitted_reply(b"Nanshe can help with C++.")
    assert len(TOKE.findall(b"generated_tokens_per_second=10.45\ngenerated_tokens_per_second=8.04"))==2
    print("PASS: strict CUDA native log recognition, evidence and synthetic-response guards")
    return 0

def main(args: list[str]) -> int:
    if args==["--self-test"]:return self_test()
    if len(args)!=7:
        print("Usage: cuda_smoke.py SERVER_EXE CLIENT_EXE granite|qwen4 GGUF ROOT 0..128 LOG_DIR",file=sys.stderr)
        return 2
    server,client,profile,model,root,layers,logs=args
    if profile not in ("granite","qwen4") or not layers.isascii() or not layers.isdigit() or len(layers)>3:
        return 2
    numeric=int(layers)
    if numeric<0 or numeric>128:return 2
    server,client,model,root,logs=map(Path,(server,client,model,root,logs))
    if not (server.is_file() and client.is_file() and model.is_file() and
            root.is_dir() and logs.is_dir() and all(p.is_absolute() for p in
            (server,client,model,root,logs))):
        print("[NANSHE] RED: explicit absolute model/executable/root/log paths required",file=sys.stderr)
        return 2
    files=[logs/x for x in ("cuda_server_stdout.txt","cuda_server_stderr.txt",
        "cuda_client_talk_stdout.txt","cuda_client_talk_stderr.txt",
        "cuda_client_repo_stdout.txt","cuda_client_repo_stderr.txt")]
    if any(p.exists() for p in files):
        print("[NANSHE] RED: CUDA evidence path collision; no overwrite",file=sys.stderr)
        return 3
    print(f"[NANSHE] CUDA candidate binaries SHA256 server={digest(server)} client={digest(client)}",
        flush=True)
    pipe=r"\\.\pipe\salix-nanshe-cuda-"+str(os.getpid())+"-"+secrets.token_hex(5)
    child:subprocess.Popen[bytes]|None=None
    try:
        with (files[0].open("xb") as server_out,files[1].open("xb") as server_err):
            child=subprocess.Popen([str(server),str(model),"--root",str(root),
                "--pipe",pipe,"--profile",profile,"--gpu-layers",str(numeric),
                "--max-requests","2"],
                stdin=subprocess.DEVNULL,stdout=server_out,stderr=server_err,
                shell=False)
            ready=False
            until=time.monotonic()+240
            while time.monotonic()<until:
                server_out.flush()
                if READY in files[0].read_bytes():
                    ready=True
                    break
                if child.poll() is not None:break
                time.sleep(.2)
            if not ready or not wait_pipe(pipe,child):
                print("[NANSHE] RED: selected GGUF/model-backed pipe did not become ready",file=sys.stderr)
                return 5
            tasks=[
                ("Hello Nanshe. Reply with one short sentence.",files[2],files[3]),
                ("/repo InferenceWorker::InferenceWorker|Which file defines the constructor?",
                    files[4],files[5])]
            for index,(question,output,error) in enumerate(tasks,1):
                started=time.monotonic()
                with (output.open("xb") as out,error.open("xb") as err):
                    try:
                        done=subprocess.run([str(client),"--pipe",pipe,
                            "--prompt",question],stdin=subprocess.DEVNULL,
                            stdout=out,stderr=err,timeout=150,check=False,shell=False)
                    except subprocess.TimeoutExpired:
                        print("[NANSHE] RED: real model response exceeded 150s watchdog",file=sys.stderr)
                        return 5
                print(f"[NANSHE] model_turn_{index}_latency_seconds={time.monotonic()-started:.3f}",
                    flush=True)
                response=output.read_bytes()
                if done.returncode!=0 or not permitted_reply(response):
                    print("[NANSHE] RED: real model frame rejected or synthetic response",file=sys.stderr)
                    return 5
                if index==2 and (b"[Verified read-only source, NOT model-generated]" not in response
                    or b"NANSHE READ-ONLY SOURCE: src\\core\\InferenceWorker.cpp" not in response):
                    print("[NANSHE] RED: missing source-provenance separation",file=sys.stderr)
                    return 5
            try:child.wait(timeout=20)
            except subprocess.TimeoutExpired:
                print("[NANSHE] RED: bounded server did not exit after two requests",file=sys.stderr)
                return 5
            if child.returncode!=0:return 5
            stderr=files[1].read_bytes()
            stdout=files[0].read_bytes()
            if len(TOKE.findall(stderr))<2:
                print("[NANSHE] RED: genuine token timing metrics unavailable",file=sys.stderr)
                return 5
            if numeric>0:
                offload=parsed_offload(stderr)
                if (b"cuda_compiled=yes" not in stdout or
                    b"gpu_runtime_available=yes" not in stdout or
                    ("configured_gpu_layers="+str(numeric)).encode() not in stdout or
                    b"cpu_fallback_used=no" not in stdout or
                    offload is None or offload[0]<=0):
                    print("[NANSHE] RED: physical GPU layer count not proven by native log",file=sys.stderr)
                    return 5
                print(f"[NANSHE] GPU native reported offloaded_layers={offload[0]}/{offload[1]}",
                    flush=True)
            elif b"configured_gpu_layers=0" not in stdout or b"status=cpu_loaded" not in stdout:
                print("[NANSHE] RED: CPU fallback baseline not confirmed",file=sys.stderr)
                return 5
            print("[NANSHE] PASS: real two-turn NSH1, source citation, backend provenance and timing; "
                "native GPU offload confirmed by llama.cpp" if numeric else
                "[NANSHE] PASS: real CPU-only two-turn NSH1 on CUDA-capable build",flush=True)
            return 0
    except OSError as failure:
        print(f"[NANSHE] RED: local smoke process/file error {type(failure).__name__}",file=sys.stderr)
        return 5
    finally:
        if child is not None and child.poll() is None:
            child.kill()
            child.wait(timeout=20)

if __name__=="__main__":
    raise SystemExit(main(sys.argv[1:]))

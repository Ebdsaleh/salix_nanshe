"""Explicit offline backend campaign. All weights and compiler paths stay local."""
from __future__ import annotations

import contextlib
import hashlib
import json
import os
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

import nanshe_cuda_smoke as smoke
import nanshe_model_profiles as profiles
from nanshe_native import Refusal, ROOT, Blocked, campaign, check, digest, local, require, verify_pe
from nanshe_evidence_inputs import read as bounded

DEFERRED = {"nanshe.datapacket.transport_binding.contract_deferred." + key for key in (
    "socket_derived_observations", "signer_isolation_and_asymmetric_scheme")}
PIPE = {"nanshe.model_pipe." + key: arg for key, arg in (
    ("gpu_policy_contract", "--self-test-gpu-policy"),
    ("cpu_profile_contract", "--self-test-profile"),
    ("synthetic_worker_contract", "--self-test"))}
REQUIRED = set(PIPE) | DEFERRED | {
    "nanshe.model_pipe.rooted_router_contract",
    "nanshe.adaptive.a12_sdl2_fixture_layer_trace",
    "nanshe.llama.granite_history_template",
    "nanshe.granite_conversation.smoke_fixture",
    "nanshe.model_stdio.offline_frame",
}
SERVER = "nanshe-model-pipe.exe"
CLIENT = "nanshe-model-acceptance-client.exe"


def discover(raw, build):
    data = json.loads(raw)
    require(data.get("kind") == "ctestInfo" and data["version"]["major"] == 1,
            "invalid CTest registry")
    names = set()
    for test in data["tests"]:
        name, command = test["name"], test.get("command")
        props = {p["name"]: p["value"] for p in test.get("properties", [])}
        require(name and name not in names and not props.get("DISABLED") and
                isinstance(command, list) and command and all(isinstance(a, str) for a in command)
                and command[0], "duplicate, disabled or missing test command")
        if name in PIPE:
            require(Path(command[0]) == build / SERVER and command[1:] == [PIPE[name]],
                    "wrong model pipe command")
        if name in DEFERRED:
            require(str(props.get("SKIP_RETURN_CODE")) == "77" and command[-1] == "expect=deferred",
                    "wrong deferral contract")
        names.add(name)
    require(REQUIRED <= names, "required backend case absent")
    for prefix, count in (("gpu_policy", 17), ("adaptive", 59)):
        require(sum(n.startswith("nanshe." + prefix + ".") for n in names) >= count,
                "incomplete backend registry")
    return names


def reconcile(raw, names):
    root = ET.fromstring(raw)
    cases = root.findall("testcase")
    require(root.tag == "testsuite" and len(cases) == len(names) == int(root.get("tests"))
            and {c.get("name") for c in cases} == names and
            all(int(root.get(k, 0)) == 0 for k in ("disabled", "errors", "failures"))
            and int(root.get("skipped")) == len(DEFERRED), "JUnit registry mismatch")
    for case in cases:
        require(case.find("failure") is None and case.find("error") is None, "failed test")
        if case.get("name") in DEFERRED:
            require(case.find("skipped") is not None and "DEFERRED" in case.findtext("system-out", ""),
                    "missing explicit deferral")
        else:
            require(case.get("status") == "run" and case.find("skipped") is None, "unexpected skip")


def build_model(r, path, toolkit=None):
    name = path.name
    path.mkdir()
    mode = "ON" if toolkit else "OFF"
    flags = ["CMAKE_BUILD_TYPE=Debug", "BUILD_SHARED_LIBS=OFF", "BUILD_TESTING=ON",
             "NANSHE_BUILD_RUNTIME=OFF", "NANSHE_ENABLE_LLAMA=ON", "NANSHE_ENABLE_NET=OFF",
             "NANSHE_CUDA_BUILD=" + mode, "GGML_CUDA=" + mode, "GGML_NATIVE=OFF",
             "FETCHCONTENT_FULLY_DISCONNECTED=ON"]
    if toolkit:
        flags += ["GGML_CUDA_CUB_3DOT2=OFF", "CMAKE_CUDA_ARCHITECTURES=75",
                  "CUDAToolkit_ROOT:PATH=" + str(toolkit),
                  "CMAKE_CUDA_COMPILER:FILEPATH=" + str(toolkit / "bin/nvcc.exe")]
    run = r.gate.run
    run(name + "-configure", "cmake", "-S", ROOT, "-B", path, "-G", "Ninja",
        "-DCMAKE_C_COMPILER=cl", "-DCMAKE_CXX_COMPILER=cl", "-DPython3_EXECUTABLE=" + sys.executable,
        *["-D" + f for f in flags], timeout=300)
    cache = dict(re.findall(r"^(\w+):\w+=(.*)$", (path / "CMakeCache.txt").read_text("utf8"), re.M))
    for flag in flags:
        key, value = flag.split("=", 1)
        if ":" in key:
            require(Path(cache[key.split(":")[0]]) == Path(value), "toolkit cache mismatch")
        else:
            require(cache.get(key) == value, "build option mismatch")
    run(name + "-build", "cmake", "--build", path, "--parallel", "4", timeout=3600)
    for exe in (SERVER, CLIENT):
        verify_pe(path / exe)
    record = r.meta["backend"][name] = {exe: digest(path / exe) for exe in (SERVER, CLIENT)}
    args = ("ctest", "--test-dir", path, "-C", "Debug")
    raw = run(name + "-registry", *args, "--show-only=json-v1", quiet=True, timeout=60)
    names = discover(raw, path)
    record.update(registry=sorted(names), registry_sha256=hashlib.sha256(raw).hexdigest())
    xml = path / "backend.xml"
    run(name + "-ctest", *args, "-j1", "--no-tests=error", "--output-on-failure",
        "--output-junit", xml, timeout=3600)
    raw = bounded(xml)
    record["junit_sha256"] = hashlib.sha256(raw).hexdigest()
    reconcile(raw, names)
    record.update(passed=len(names - DEFERRED), deferred=sorted(DEFERRED))


SEARCH = "nanshe-repo-search.exe"
SYMBOL = "InferenceWorker::InferenceWorker"
SOURCE = b"NANSHE READ-ONLY SOURCE: src\\core\\InferenceWorker.cpp"
OUTCOMES = {b"completed", b"partial", b"failed", b"cancelled", b"refused"}
STOPS = set(b"model-eog configured-stop total-tokens context output-bytes deadline cancelled "
            b"resource-pressure decode-error invalid-output unknown-legacy admission-refused".split())


def search_control(r, build):
    """Same reader, actual checkout and literal as smoke, without inference."""
    exe = build / SEARCH
    verify_pe(exe)
    key = build.name + "-source-search"
    control = r.meta["backend"][key] = {"sha256": digest(exe), "status": "RED"}
    try:
        raw = r.gate.run(key, exe, ROOT, SYMBOL, timeout=30, quiet=True)
    finally:
        control["exit"] = r.gate.exit
    require(SOURCE in raw and re.search(rb"(?m)^LINE [0-9]+: InferenceWorker::InferenceWorker\(", raw),
            "source discovery did not return the constructor")
    # Separate synthetic boundary checks never stand in for the checkout or model.
    root = build.parent / (build.name + "-depth-control")
    root.mkdir()
    target = root / "src/core/InferenceWorker.cpp"
    target.parent.mkdir(parents=True)
    target.write_bytes(b"InferenceWorker::InferenceWorker() {}\n")
    sixth = root / "src/datapacket/windows/research/tests/fixtures"
    sixth.mkdir(parents=True)
    sample = r.gate.run(key + "-depth6", exe, root, SYMBOL, timeout=30, quiet=True)
    require(SOURCE in sample, "depth-six control failed")
    control["depth6_exit"] = r.gate.exit
    (sixth / "deeper").mkdir()
    r.gate.run(key + "-depth7", exe, root, SYMBOL, timeout=30, quiet=True, probe=True)
    control["depth7_exit"] = r.gate.exit
    require(r.gate.exit == 7, "depth-seven search must refuse the incomplete candidate set")
    control["status"] = "PASS"


def smoke_observations(folder, layers):
    """Diagnostic only. Never forward output, paths or free-form log fields."""
    def read(name):
        p = folder / ("cuda_" + name + ".txt")
        try:
            return bounded(p, 2 << 20)
        except (OSError, Refusal):
            return None

    result = {"requested_layers": layers}
    server = read("server_stdout") or b""
    log = read("server_stderr") or b""
    result["ready_seen"] = smoke.READY in server
    result["offload_records"] = len(smoke.OFFLOAD.findall(log))
    if result["offload_records"] == 1:
        result["observed_layers"] = smoke.parsed_offload(log)
    result["fallback_seen"] = b"cpu_fallback_used=yes" in server
    lines = [line for line in log.splitlines() if line.startswith(b"[Nanshe] feature_execution v=1 ")]
    result["producer_records"] = len(lines)
    for seq, name in enumerate(("talk", "repo"), 1):
        data = read("client_" + name + "_stdout")
        err = read("client_" + name + "_stderr")
        row = result[name] = {}
        if err and err.strip() == b"RED: model NSH1 timed out or frame failed":
            row["client"] = "timeout_or_frame_failure"
        elif err and err.strip() == b"RED: server failed or rejected inference":
            row["client"] = "nonresponse_empty_or_error"
        elif data is None:
            row["client"] = "no_capture"
        elif not data.strip():
            row["client"] = "empty"
        elif not smoke.permitted_reply(data):
            row["client"] = "synthetic_or_error_marker"
        else:
            row["client"] = "permitted_stdout"
        if data is not None:
            row.update(stdout_bytes=len(data), stdout_sha256=hashlib.sha256(data).hexdigest())
            if name == "repo":
                row["citation_seen"] = SOURCE in data
        matches = [line for line in lines if b"seq=" + str(seq).encode() in line.split()]
        row["producer_count"] = len(matches)
        if len(matches) == 1:
            for key, allowed in (("outcome", OUTCOMES), ("stop", STOPS),
                                 ("composition", {b"frame", b"error"})):
                values = re.findall(rb"(?:^| )" + key.encode() + rb"=([^ ]+)", matches[0])
                row[key] = values[0].decode("ascii") if len(values) == 1 and values[0] in allowed else "unknown"
    return result


def witness(folder, head, cuda, layers, profile):
    stdout = bounded(folder / "cuda_server_stdout.txt")
    stderr = bounded(folder / "cuda_server_stderr.txt")
    facts = {"requested_gpu_layers": str(layers), "configured_gpu_layers": str(layers),
             "cuda_compiled": "yes" if cuda else "no", "cpu_fallback_used": "no",
             "Profile": profile, "cpu_fallback": "strict",
             "status": "gpu_requested_loaded" if layers else "cpu_loaded"}
    if layers:
        facts["gpu_runtime_available"] = "yes"
    for key, value in facts.items():
        require(re.findall(rb"(?<!\S)" + key.encode() + rb"=(\S+)", stdout) == [value.encode()],
                "missing or inconsistent backend provenance")
    counts = smoke.OFFLOAD.findall(stderr)
    offload = smoke.parsed_offload(stderr)
    require(len(counts) <= 1 and (not offload or offload[0] <= offload[1]), "ambiguous placement")
    if layers:
        require(cuda and offload and offload[0] > 0, "positive CUDA placement unproven")
    else:
        require(not offload or not offload[0], "unexpected CPU offload")
    lines = [line for line in stderr.splitlines() if line.startswith(b"[Nanshe] feature_execution ")]
    require(len(lines) == 2, "expected one producer record per request")
    turns = []
    for index, kind in enumerate(("talk", "repo"), 1):
        items = lines[index-1].decode("ascii").split()[2:]
        row = dict(field.split("=", 1) for field in items)
        require(len(row) == len(items) and row["v"] == "1" and row["source_commit"] == head
                and row["seq"] == str(index) and row["budget"] == "adaptive"
                and row["composition"] == "frame" and row["result_kind"] == "typed"
                and row["outcome"] == "completed" and row["marked"] == "0"
                and row["stop"] != "unknown", "unconfirmed turn")
        for field in ("pid", "process_start_100ns", "worker_instance", "ticket", "body_bytes", "payload_bytes"):
            require(row[field].isdigit() and int(row[field]) > 0, "missing identity or size")
        for field in ("body_sha256", "payload_sha256"):
            require(re.fullmatch("[0-9a-f]{64}", row[field]), "missing producer digest")
        counters = []
        for field in ("sampled", "accepted", "emitted"):
            require(re.fullmatch("measured:[0-9]+", row[field]), "missing counter")
            counters.append(int(row[field].split(":")[1]))
        require(counters[0] >= counters[1] >= counters[2] > 0, "invalid generation counters")
        # Windows text-mode cout writes one trailing newline and expands LF to CRLF.
        wire = bounded(folder / ("cuda_client_" + kind + "_stdout.txt")).replace(b"\r\n", b"\n")
        wire.decode("utf8", "strict")
        require(wire.endswith(b"\n") and len(wire)-1 == int(row["payload_bytes"])
                and hashlib.sha256(wire[:-1]).hexdigest() == row["payload_sha256"],
                "client stdout differs from final payload")
        keys = ("pid process_start_100ns worker_instance ticket seq outcome stop backend budget "
                "candidate_total_tokens applied_total_tokens sampled accepted emitted body_bytes "
                "payload_bytes body_sha256 payload_sha256 transport_receipt").split()
        turns.append({k: row[k] for k in keys})
    require(all(turns[0][k] == turns[1][k] for k in ("pid", "process_start_100ns", "worker_instance"))
            and turns[0]["ticket"] != turns[1]["ticket"], "mixed child or repeated ticket")
    return dict(facts, native_layers=offload, turns=turns, client_stdout="matched", VCCC="UNCORRELATED")


@contextlib.contextmanager
def child_environment(values):
    # Single-threaded launcher. Do not pass settings, inherited budgets or tokens
    # to compilers, CTest or the model pipe. Restore for source postflight.
    previous = dict(os.environ)
    try:
        os.environ.clear()
        os.environ.update(values)
        yield
    finally:
        os.environ.clear()
        os.environ.update(previous)


def inputs(env, cuda):
    try:
        for profile in profiles.PROFILES:
            key = profiles.ENV_KEYS[profile]
            if key in env:
                check(local(Path(env[key])), "Non-local profile override.")
            else:
                check(local(profiles.setting(profile, env)), "Non-local profile setting.")
        models = {p: profiles.resolve(p, None, env)[0] for p in profiles.PROFILES}
        check(all(local(p) for p in models.values()) and len(set(models.values())) == 2,
              "Need separate local Granite and Qwen4 settings.")
        profiles.source_root(str(ROOT))
        if not cuda:
            return models, None, 0
        layers = profiles.layer_count(env.get("NANSHE_GPU_LAYERS", "12"))
        saved = profiles.setting_file(env)
        if "NANSHE_CUDA_ROOT" in env:
            check(local(Path(env["NANSHE_CUDA_ROOT"])), "Non-local toolkit override.")
        elif saved:
            check(local(saved), "Non-local toolkit setting.")
        selected = profiles.selected_root(env, saved)
        check(selected and local(selected[1]), "Local CUDA toolkit unavailable.")
        return models, selected[1], layers
    except (profiles.ConfigurationError, OSError) as exc:
        raise Blocked("Check local profiles, positive layers and CUDA settings.") from exc


def run_backend_profile(r, work):
    r.rows.pop("Trained model / CUDA / VCCC", None)
    r.rows.update({"Native scope": "Backend Debug, sequential local NSH1",
                   "VCCC attended": "NOT_RUN (external)", "Release / benchmark": "NOT_RUN"})
    report = r.meta["backend"] = {}
    lanes = (("cpu-model", ("C0",)), ("cuda-model", ("C1", "C2")))
    for name, modes in lanes:
        r.rows[name] = "NOT_RUN"
        for mode in modes:
            for profile in profiles.PROFILES:
                r.rows[mode + "-" + profile] = "NOT_RUN"
    fixture = work / "cpu-fixture"
    fixture.mkdir()
    campaign(r, fixture)
    env = dict(os.environ)
    child = {k: v for k, v in env.items() if not k.upper().startswith(
        ("NANSHE_", "VCCC_", "CMAKE_", "CTEST_", "CUDAFLAGS", "NVCC_"))
        and not re.search("SECRET|TOKEN|PASSWORD|API_KEY", k.upper())}
    child["PYTHONDONTWRITEBYTECODE"] = "1"
    for name, modes in lanes:
        cuda = name == "cuda-model"
        path = work / name
        with r.stage(name):
            r.rows[name] = "BLOCKED"
            models, toolkit, layers = inputs(env, cuda)
            scoped = dict(child)
            if toolkit:
                version = profiles.compiler_version(toolkit)
                check(version, "Unsupported nvcc.")
                try:
                    scoped = profiles.cuda_runtime_env(dict(child, NANSHE_CUDA_ROOT=str(toolkit)))
                except profiles.ConfigurationError as exc:
                    raise Blocked("CUDA runtime unavailable.") from exc
                scoped.pop("NANSHE_CUDA_ROOT", None)
                report["nvcc"] = dict(version=version, sha256=digest(toolkit / "bin/nvcc.exe"))
            hashes = {p: digest(model) for p, model in models.items()}
            require(report.setdefault("models", hashes) == hashes, "profile changed between lanes")
            r.rows[name] = "RED"
            with child_environment(scoped):
                build_model(r, path, toolkit)
            r.rows[name] = "PASS build and tests, two declared deferrals"
            # Preserve all six model trials even if independent discovery fails.
            with r.stage(name + "-source-search"), child_environment(scoped):
                search_control(r, path)
            if r.gate.exit in ("interrupted", "timeout"):
                return
            for mode in modes:
                for profile, model in models.items():
                    label = mode + "-" + profile
                    count = layers if mode == "C2" else 0
                    folder = work / label
                    folder.mkdir()
                    r.rows[label] = "RED"
                    with r.stage(label), child_environment(dict(scoped, NANSHE_FEATURE_EXECUTION="1")):
                        try:
                            r.gate.run(label, sys.executable, "-I", "-B", Path(smoke.__file__),
                                       path / SERVER, path / CLIENT, profile, model, ROOT, str(count),
                                       folder, timeout=680, quiet=True)
                        finally:
                            # Capture before witness validation, including nonzero child exits.
                            report[label + "-observations"] = {"smoke_exit": r.gate.exit}
                            try:
                                report[label + "-observations"].update(smoke_observations(folder, count))
                            except (OSError, ValueError, Refusal):
                                report[label + "-observations"]["capture"] = "unavailable"
                        require(digest(model) == hashes[profile] and
                                all(digest(path / exe) == report[name][exe] for exe in (SERVER, CLIENT)),
                                "model or executable changed")
                        report[label] = witness(folder, r.head, cuda, count, profile)
                        r.rows[label] = "PASS NSH1 smoke and producer/client stdout match"
                    if r.gate.exit in ("interrupted", "timeout"):
                        return
        if r.gate.exit in ("interrupted", "timeout"):
            return

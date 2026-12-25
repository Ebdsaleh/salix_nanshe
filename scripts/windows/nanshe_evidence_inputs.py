"""Bounded, read-only intake of Nanshe diagnostics. Never extract an archive."""

import ctypes
import hashlib
import io
import json
import os
import re
import stat
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

from eridu import TESTS, complete
from gate_diagnostics import require, safe_tail
from gate_privacy import clean_report, sanitize

ORIGINAL = "Nanshe-B02-2ad21f9-d5d19cb9b2.zip"
FAILED_PIN = "2ad21f9beff00b0b1854d958d3ce483b043b595c"
BASE_PEER = "ec21c71cb4cdb225d0c277375cfff878b54509f8"
RUN = r"NANSHE-\d{8}-\d{6}-[a-f0-9]{8}"
LOG = re.compile(
    r"(?:console_output|sync_model_provenance|runner_stderr|ctest-(?:discovery-)?[0-9-]+)\.txt"
)
LIMIT = 32 << 20


def local(path):
    """Reject UNC, device, mapped, reparse, cloud recall and symlink paths before reading."""
    if (
        not path.is_absolute()
        or ".." in path.parts
        or str(path).startswith(("//", "\\\\"))
    ):
        return False
    if os.name == "nt":
        if not re.fullmatch(r"[A-Za-z]:", path.drive) or ":" in str(path)[2:]:
            return False
        if ctypes.windll.kernel32.GetDriveTypeW(path.anchor) not in (2, 3, 6):
            return False
    for part in (*reversed(path.parents), path):
        try:
            info = part.lstat()
        except FileNotFoundError:
            return True
        except OSError:
            return False
        if (
            stat.S_ISLNK(info.st_mode)
            or getattr(info, "st_file_attributes", 0) & 0x441400
        ):
            return False
    return True


def read(path, limit=LIMIT):
    require(local(path) and path.is_file(), "unsafe or missing local evidence file")
    require(path.stat().st_size <= limit, "input exceeds local evidence limit")
    with path.open("rb") as f:
        data = f.read(limit + 1)
    require(len(data) <= limit, "input grew beyond local evidence limit")
    return data


def models():
    result = {}
    base = os.environ.get("LOCALAPPDATA")
    for kind, name in (
        ("active", "active_model.txt"),
        ("granite", "granite_model.txt"),
        ("qwen4", "qwen4_model.txt"),
    ):
        value = os.environ.get(
            "NANSHE_MODEL" if kind == "active" else "NANSHE_" + kind.upper() + "_MODEL"
        )
        config = Path(base) / "SalixNanshe" / name if base else None
        try:
            if not value and config and local(config) and config.is_file():
                value = read(config, 4096).decode("utf-8-sig").strip()
            if not value:
                result[kind] = "not configured"
                continue
            path = Path(value)
            if path.suffix.lower() != ".gguf" or not local(path):
                result[kind] = "unsafe or nonlocal path ignored"
            else:
                result[kind] = "present" if path.is_file() else "missing"
        except (ValueError, OSError, RuntimeError):
            result[kind] = "configuration unavailable"
    return ", ".join(f"{k} {v}" for k, v in result.items())


def private_text(raw):
    value = sanitize(raw.decode("utf-8", "backslashreplace"))
    # Keep diagnostic filenames while withholding user directories and model paths.
    value = re.sub(r'(?i)(?:[a-z]:[\\/]|/)[^"\r\n<>]*?\.gguf\b', "[MODEL]", value)
    value = re.sub(r"(?i)[a-z]:[\\/]Users[\\/][^/\\\r\n<>]+", "[USERPROFILE]", value)
    return value.replace(str(Path.home()) + os.sep, "[HOME]/").encode()


def candidates(folders, pattern):
    found = []
    for folder in dict.fromkeys(folders):
        if not local(folder) or not folder.is_dir():
            continue
        with os.scandir(folder) as entries:
            for entry in entries:
                if pattern.fullmatch(entry.name) and local(Path(entry.path)):
                    found.append(
                        (
                            entry.stat(follow_symlinks=False).st_mtime_ns,
                            Path(entry.path),
                        )
                    )
    return [p for _, p in sorted(found, reverse=True)]


def archive(path):
    data = read(path)
    digest = hashlib.sha256(data).hexdigest()
    side = path.with_suffix(".zip.sha256")
    require(local(side), "unsafe archive checksum path")
    checked = side.exists()
    if checked:
        require(
            read(side, 512).decode("ascii").splitlines() == [digest + "  " + path.name],
            "saved evidence checksum mismatch",
        )
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        files = z.infolist()
        require(
            0 < len(files) <= 128 and sum(f.file_size for f in files) <= LIMIT,
            "archive exceeds the evidence intake limit",
        )
        require(
            len({f.filename.casefold() for f in files}) == len(files),
            "duplicate evidence member",
        )
        for item in files:
            name = item.filename.rstrip("/")
            require(
                re.fullmatch(r"[\w./-]+", name)
                and not name.startswith("/")
                and not set(name.split("/")) & {"", ".", ".."}
                and not stat.S_ISLNK(item.external_attr >> 16),
                "unsafe evidence member",
            )
        require(z.testzip() is None, "saved archive CRC mismatch")
        members = {f.filename: z.read(f) for f in files if not f.is_dir()}
        if z.comment:
            require(
                json.loads(z.comment)["files"]
                == {
                    key: {
                        "bytes": len(value),
                        "sha256": hashlib.sha256(value).hexdigest(),
                    }
                    for key, value in members.items()
                },
                "saved archive manifest mismatch",
            )
    print(
        "Saved archive",
        path.name,
        "SHA-256",
        digest,
        "sidecar verified" if checked else "NO SIDECAR - unverified history",
    )
    return members, checked


def saved_b02(record, folders):
    """Keep the original RED distinct from any newer source's evidence."""
    paths = candidates(folders, re.compile(r"Nanshe-B02-[a-f0-9]{7}-[a-f0-9]{10}\.zip"))
    original = next((p for p in paths if p.name == ORIGINAL), None)
    other = next(
        (
            p
            for p in paths
            if p.name != ORIGINAL and record.head.startswith(p.name[11:18])
        ),
        None,
    )
    if original:
        record.rows["B02 original"] = (
            "NATIVE_RED exit 8 at 2ad21f9 (archive found, verification incomplete)"
        )
    for path, label in ((original, "original"), (other, "current")):
        if not path:
            continue
        with record.stage("b02-" + label):
            read_b02(record, path, label)


def read_b02(record, path, label):
    record.gate.begin("b02-" + label, "verify saved B02 logs and JUnit")
    members, verified = archive(path)
    require(
        "gate.txt" in members and set(members) <= {"ctest.xml", "gate.txt"},
        "unexpected B02 inventory",
    )
    raw = members["gate.txt"]
    text = raw.decode("utf-8", "backslashreplace")
    source = FAILED_PIN if label == "original" else record.head
    peer = BASE_PEER if label == "original" else record.peer_pin or BASE_PEER
    require(
        text.splitlines()[:1] == [f"Nanshe {source} VCCC {peer}"],
        "saved B02 source or peer mismatch",
    )
    record.files[f"b02/{label}/gate.txt"] = private_text(raw)
    failed = []
    if "ctest.xml" in members:
        xml = private_text(clean_report(members["ctest.xml"]))
        record.files[f"b02/{label}/ctest.xml"] = xml
        try:
            failed = [
                t.get("name")
                for t in ET.fromstring(xml).findall(".//testcase")
                if t.get("name") in TESTS and not complete(t)
            ]
        except ET.ParseError:
            print("Incomplete prior JUnit retained.")
    codes = re.findall(
        r"(?m)^(?:RED command failed with exit |RED stage=[\w.-]+ exit=)(-?\d{1,10})\b",
        text,
    )
    status = (
        "RED"
        if label == "original" or re.search(r"(?m)^RED", text) or failed
        else "record found"
    )
    detail = (
        status
        + (" exit " + codes[0] if codes else "")
        + (" / " + ", ".join(sorted(set(failed))) if failed else "")
    )
    if not verified:
        detail += " (unverified historical record)"
    record.rows["B02 " + label] = (
        "NATIVE_RED exit 8 at 2ad21f9, saved record: " if label == "original" else ""
    ) + detail
    markers = safe_tail(record.files[f"b02/{label}/gate.txt"], TESTS)
    if markers:
        record.rows["B02 " + label + " diagnostics"] = " / ".join(markers)
    # The 2ad21f9 driver runs a source postflight in finally. The final
    # command in its transcript cannot be assumed to be the failed child.
    if failed:
        record.rows["B02 " + label + " CTest"] = "Failed or incomplete: " + ", ".join(
            sorted(set(failed))
        )
    if label == "current" and status == "RED":
        record.problem("RED", "saved B02 result", detail)


def sync_files(path):
    """Only admit build logs, never private chat, model or checkpoint artifacts."""
    if path.is_dir():
        run = path.name
        if not any(
            local(path / name) and (path / name).is_file()
            for name in ("manifest.txt", "sync_model_provenance.txt")
        ):
            return None
        entries = {}
        for f in path.iterdir():
            if f.name not in ("manifest.txt", "checksums.sha256") and not LOG.fullmatch(
                f.name
            ):
                return None
            require(len(entries) < 128, "too many run diagnostics")
            entries[f.name] = read(f, LIMIT - sum(map(len, entries.values())))
    else:
        files, _checked = archive(path)
        run = path.stem.removeprefix("Nanshe_Evidence_")
        if path.name == "Nanshe_Evidence.zip":
            roots = {name.partition("/")[0] for name in files}
            if len(roots) != 1 or not re.fullmatch(RUN, next(iter(roots))):
                return None
            run = roots.pop()
        entries = {
            k[len(run) + 1 :]: v for k, v in files.items() if k.startswith(run + "/")
        }
    if any(
        k not in ("manifest.txt", "checksums.sha256") and not LOG.fullmatch(k)
        for k in entries
    ):
        return None
    if "manifest.txt" not in entries or "checksums.sha256" not in entries:
        if (
            path.is_dir()
            and entries.get("sync_model_provenance.txt", b"").strip()
            == b"command=sync-model"
        ):
            return None, True, {k: v for k, v in entries.items() if LOG.fullmatch(k)}
        return None
    fields = dict(
        line.split("=", 1)
        for line in entries["manifest.txt"].decode("utf-8").splitlines()
        if "=" in line
    )
    marked = (
        entries.get("sync_model_provenance.txt", b"").strip() == b"command=sync-model"
    )
    legacy = any(re.fullmatch(r"ctest-\d+-\d+\.txt", n) for n in entries)
    if not marked and (not legacy or fields.get("outcome") == "MANUAL"):
        return None
    require(
        fields.get("run_id") == run
        and re.fullmatch(RUN, run)
        and re.fullmatch("[0-9a-f]{40}", fields.get("source_head", ""))
        and fields.get("outcome") in ("PASS", "FAIL")
        and re.fullmatch(r"[0-9]{1,10}", fields.get("exit_code", "")),
        "invalid historical build manifest",
    )
    require(
        "console_output.txt" in entries and "checksums.sha256" in entries,
        "historical build logs or hashes missing",
    )
    hashes = {
        line[66:]: line[:64]
        for line in entries["checksums.sha256"].decode("utf-8").splitlines()
    }
    selected = {k: v for k, v in entries.items() if LOG.fullmatch(k)}
    require(
        all(
            hashes.get(k) == hashlib.sha256(v).hexdigest() for k, v in selected.items()
        ),
        "historical build log hash mismatch",
    )
    return fields, marked, selected


def saved_counts(logs):
    """Report only complete CTest inventories with a matching summary."""
    reports = []
    for name, raw in logs.items():
        if not re.fullmatch(r"ctest-\d+-\d+\.txt", name):
            continue
        text = raw.decode("utf-8", "replace")
        counts = re.findall(
            r"(?m)^\d+% tests passed, (\d{1,6}) tests failed out of (\d{1,6})\s*$", text
        )
        cases = re.findall(
            r"(?m)^\s*\d+/(\d+) Test\s+#(\d+): .+?(?:\s|\.)(?:\*\*\*)?(Passed|Skipped|Failed|Timeout|Not Run|Exception)\b",
            text,
        )
        if len(counts) != 1:
            continue
        failed, total = map(int, counts[0])
        if (
            not total
            or len(cases) != total
            or len({c[1] for c in cases}) != total
            or any(int(c[0]) != total for c in cases)
        ):
            continue
        passed = sum(state == "Passed" for _, _, state in cases)
        skipped = sum(state == "Skipped" for _, _, state in cases)
        if passed + skipped + failed == total:
            reports.append((passed, skipped, failed))
    if len(reports) == 1:
        passed, skipped, failed = reports[0]
        return f"{passed} passed, {skipped} skipped, {failed} failed", bool(failed)
    return "", False


def saved_sync(record, folders, logdir):
    pattern = re.compile(r"Nanshe_Evidence_" + RUN + r"\.zip")
    paths = candidates([*folders, logdir / "archives"], pattern) + candidates(
        [logdir / "runs"], re.compile(RUN)
    )
    paths.sort(key=lambda p: p.stem.removeprefix("Nanshe_Evidence_"), reverse=True)
    if not paths:
        paths = candidates(folders, re.compile(r"Nanshe_Evidence\.zip"))
    seen = set()
    for path in paths[:32]:
        run = path.stem.removeprefix("Nanshe_Evidence_")
        if run in seen:
            continue
        seen.add(run)
        result = None
        with record.stage("saved-build"):
            record.gate.begin("saved-build", "verify local build logs and checksums")
            result = sync_files(path)
        if not result:
            continue
        fields, marked, logs = result
        if fields:
            run = fields["run_id"]
        category = "sync-model history" if marked else "legacy build history"
        if category in record.rows:
            continue
        for name, data in logs.items():
            record.files["history/" + run + "/" + name] = private_text(data)
        if fields is None:
            record.rows[category] = (
                "INCOMPLETE - unverified logs, no confirmed source or exit"
            )
            record.problem(
                "BLOCKED",
                "saved sync-model",
                "Incomplete saved run. No result inferred.",
            )
            break
        code = fields["exit_code"]
        counts, failed = saved_counts(logs)
        if counts:
            record.rows[category + " CTest"] = counts
        status = (
            "RED"
            if fields["outcome"] == "FAIL" or int(code) or failed
            else "reported PASS"
        )
        head = fields["source_head"]
        record.rows[category] = f"{status} exit {code} at {head[:12]}" + (
            "" if marked else " (command unknown)"
        )
        print(category, run, head, status, "exit", code)
        diagnostics = safe_tail(logs["console_output.txt"], set())
        if status == "RED" and diagnostics:
            record.rows[category + " diagnostics"] = " / ".join(diagnostics)
        if head == record.head and status == "RED":
            record.problem("RED", category, "saved build failure, exit " + code)
        if marked or len(record.files) > 64:
            break
    if len(paths) > 32:
        print("History lookup restricted to the latest 32 candidate paths.")


def flat_tests(record, logdir):
    """Keep the most recent standalone test/discovery pair separate from pinned history."""
    paths = candidates(
        [logdir], re.compile(r"nanshe-ctest-(?:discovery-)?\d{1,5}-\d{1,5}\.txt")
    )
    if not paths:
        return
    suffix = paths[0].name.split("ctest-", 1)[1].removeprefix("discovery-")
    available = {}
    for name in ("ctest-" + suffix, "ctest-discovery-" + suffix):
        path = logdir / ("nanshe-" + name)
        if path in paths:
            available[name] = read(path)
            record.files["unattributed/" + name] = private_text(available[name])
    counts, _ = saved_counts(available)
    record.rows["Standalone CTest history"] = "Source unknown, " + (
        counts or "no complete result"
    )

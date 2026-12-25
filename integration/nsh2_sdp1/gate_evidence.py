"""Local-only B02 archive creation and readback. No evidence is transmitted."""

import hashlib
import io
import json
import os
import tempfile
import uuid
import zipfile
from contextlib import ExitStack
from pathlib import Path

from gate_diagnostics import require

PASS = "PASS paired Windows fixture 11/11. GUI, real model and external HTTPS untested."


def sha(data):
    return hashlib.sha256(data).hexdigest()


def manifest(members):
    # The VCCC reader requires exactly gate.txt and ctest.xml on success.
    # A ZIP comment can cover every member without a self-referential digest.
    record = {
        "format": "Nanshe-native-evidence-v1"
        if "native.json" in members
        else "Nanshe-B03-evidence-v1"
        if "manifest.json" in members
        else "Nanshe-B02-evidence-v1",
        "files": {
            name: {"bytes": len(data), "sha256": sha(data)}
            for name, data in members.items()
        },
    }
    return json.dumps(record, sort_keys=True, indent=2).encode("ascii")


def pack(members, compression):
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w", compression) as z:
        for name, content in members.items():
            z.writestr(name, content)
        z.comment = manifest(members)
    return data.getvalue()


def verify(path, expected):
    raw = path.read_bytes()
    with zipfile.ZipFile(io.BytesIO(raw)) as z:
        require(
            sorted(z.namelist()) == sorted(expected), "unexpected archive inventory"
        )
        require(z.comment == manifest(expected), "ZIP manifest mismatch")
        for info in z.infolist():
            data = expected[info.filename]
            require(info.file_size == len(data), "ZIP member length mismatch")
            # Reading to EOF also checks each CRC.
            require(z.read(info) == data, "ZIP member readback mismatch")
    return sha(raw)


def remove_ours(path, identity):
    try:
        if os.path.samestat(identity, path.lstat()):
            path.unlink()
    except OSError:
        print("Cleanup could not remove an incomplete evidence file.")


def write_new(path, data, rollback):
    # Exclusive open protects old archives and orphaned companions, including
    # collisions between selection and creation. Roll back our own files only.
    with path.open("xb") as f:
        rollback.callback(remove_ours, path, os.fstat(f.fileno()))
        require(f.write(data) == len(data), "short evidence write")
        f.flush()
        os.fsync(f.fileno())


def write_pair(folder, prefix, members, gate, compression, *, family="Nanshe-B02"):
    gate.begin("archive-create", "write evidence ZIP")
    data = pack(members, compression)
    if family == "Nanshe-B02" and not gate.failures:
        require(
            len(data) < 16 << 20 and sum(map(len, members.values())) <= 32 << 20,
            "VCCC evidence size limit exceeded, complete RED logs retained",
        )
    for _ in range(4):
        archive = folder / f"{family}-{prefix}-{uuid.uuid4().hex[:10]}.zip"
        side = archive.with_suffix(".zip.sha256")
        if os.path.lexists(archive) or os.path.lexists(side):
            continue
        try:
            with ExitStack() as rollback:
                gate.begin("archive-create", "write evidence ZIP")
                write_new(archive, data, rollback)
                gate.begin("archive-verify", "read back ZIP and verify member hashes")
                digest = verify(archive, members)
                require(digest == sha(data), "ZIP readback digest mismatch")
                checksum = f"{digest}  {archive.name}\n".encode("ascii")
                gate.begin("sidecar-create", "write SHA-256 companion")
                write_new(side, checksum, rollback)
                gate.begin("sidecar-verify", "read back SHA-256 companion and ZIP")
                require(
                    side.read_bytes() == checksum
                    and sha(archive.read_bytes()) == digest,
                    "evidence checksum readback mismatch",
                )
                rollback.pop_all()
                return archive, side, digest
        except FileExistsError:
            continue
    raise FileExistsError("could not reserve fresh evidence paths")


def log_members(transcript, report, gate):
    result = "RED B02 acceptance incomplete" if gate.failures else PASS
    members = {"gate.txt": (transcript.getvalue() + result + "\n").encode("utf-8")}
    if report is not None:
        members["ctest.xml"] = report
    return members


def retain(dest, prefix, transcript, report, gate):
    return retain_bundle(
        dest, prefix, gate, lambda: log_members(transcript, report, gate)
    )


def retain_bundle(
    dest, prefix, gate, contents, *, family="Nanshe-B02", retry_in_place=False
):
    """Retry storage only. A delivery failure invalidates PASS, never the first RED."""
    for attempt in range(3 if retry_in_place and dest is not None else 2):
        with gate.capture():
            gate.begin("evidence-directory", "select local evidence directory")
            if dest is not None and (attempt == 0 or (retry_in_place and attempt == 1)):
                folder = dest.absolute()
            elif not retry_in_place and dest is not None and dest.name == "Desktop":
                folder = dest.absolute().parent
            else:
                folder = Path(tempfile.mkdtemp(prefix="Nanshe-evidence-")).absolute()
            compression = zipfile.ZIP_STORED if attempt else zipfile.ZIP_DEFLATED
            members = contents()
            return write_pair(
                folder, prefix, members, gate, compression, family=family
            ), None

    # No valid pair was possible. Retain the sanitized diagnostics independently
    # of the build directory. Do not advertise a partial archive for attachment.
    with gate.capture():
        gate.begin("recovery-directory", "retain unbundled diagnostics")
        folder = Path(tempfile.mkdtemp(prefix="Nanshe-recovery-")).absolute()
        members = contents()
        index_name = (
            "archive-index.json" if "manifest.json" in members else "manifest.json"
        )
        for name, data in {**members, index_name: manifest(members)}.items():
            (folder / name).parent.mkdir(parents=True, exist_ok=True)
            with (folder / name).open("xb") as f:
                f.write(data)
            require((folder / name).read_bytes() == data, "recovery readback failed")
        return None, folder
    return None, None


def summary(pair, recovery, gate):
    print("\n========== NANSHE B02", "RED" if gate.failures else "PASS", "==========")
    for failure in gate.failures:
        print(failure)
    if gate.failed_cases:
        print("Failed or incomplete CTests:", ", ".join(gate.failed_cases))
    if pair:
        archive, side, digest = pair
        print("Verified ZIP:", archive)
        print("Verified SHA-256 file:", side)
        print("SHA-256:", digest)
        print("To share with the Nanshe developer, choose + > Add files in this chat.")
        print("Paste this entire path into File name and choose Open:")
        print(archive)
        print("File Explorer folder:", archive.parent)
        print(
            "Attach just the ZIP. No extraction or extra command. Nothing was uploaded."
        )
        if not gate.failures:
            print(PASS)
    else:
        print("RED: No verified archive and checksum pair. Nothing was uploaded.")
        if recovery:
            print("Local diagnostics retained in:", recovery)
        else:
            print("No writable recovery storage was available.")

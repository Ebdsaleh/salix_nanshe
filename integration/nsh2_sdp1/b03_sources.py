"""Read only committed local objects. Construct disposable B03 build roots."""

import hashlib
import os
import re
import sys
from pathlib import Path

from gate_diagnostics import require

NANSHE = (
    "2a18384955eb82857f32592f9f2cff99943824f7",
    "2b3b2b9567680353e496518829389d9dc54d500b",
)
VCCC = (
    "df058bcbaea2a710071f121efa1e8d723b735275",
    "90d39f34e608d69a1f3cfb83c7332c68658e83a8",
)
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.append(str(ROOT / "scripts/windows"))
from nanshe_evidence_inputs import local


class Missing(Exception):
    """A fixed prerequisite diagnostic, never arbitrary child output."""


def offline():
    for key in list(os.environ):
        if key.startswith("GIT_") or key in (
            "CMAKE_TOOLCHAIN_FILE",
            "CMAKE_PROJECT_INCLUDE",
            "CMAKE_GENERATOR",
            "CMAKE_GENERATOR_PLATFORM",
            "CMAKE_GENERATOR_TOOLSET",
            "CMAKE_PREFIX_PATH",
            "CMAKE_PROJECT_TOP_LEVEL_INCLUDES",
            "CTEST_PARALLEL_LEVEL",
            "CTEST_TEST_TIMEOUT",
            "CMAKE_BUILD_PARALLEL_LEVEL",
        ):
            del os.environ[key]
    os.environ.update(
        GIT_CONFIG_GLOBAL=os.devnull,
        GIT_CONFIG_NOSYSTEM="1",
        GIT_ALLOW_PROTOCOL="",
        GIT_NO_LAZY_FETCH="1",
        GIT_NO_REPLACE_OBJECTS="1",
        GIT_OPTIONAL_LOCKS="0",
        GIT_TERMINAL_PROMPT="0",
        PYTHONDONTWRITEBYTECODE="1",
    )


def git(gate, repo, label, *args, probe=False):
    return gate.run(
        label, "git", "-C", repo, *args, timeout=120, quiet=True, probe=probe
    )


def check(gate, name, repo, revision, tree=None):
    head = (
        git(gate, repo, name + "-identity", "log", "-1", "--format=%H %T")
        .decode("ascii")
        .split()
    )
    print(name, *head)
    require(
        len(head) == 2 and head[0] == revision and (not tree or head[1] == tree),
        "unexpected source commit or tree",
    )
    status = git(
        gate,
        repo,
        name + "-clean",
        "status",
        "--porcelain=v1",
        "-uall",
        "--ignore-submodules=none",
    )
    require(not status, "checkout has modified or untracked files")
    return head[1]


def blob(data):
    return hashlib.sha1(f"blob {len(data)}\0".encode() + data).hexdigest()


def exact(gate, name, repo, pin, *, driver=False):
    tree = check(gate, name, repo, *pin)
    inventory = git(gate, repo, name + "-inventory", "ls-tree", "-rz", "HEAD")
    gate.begin(name + "-bytes", "compare files with pinned Git blobs")
    files = set()
    for row in inventory.rstrip(b"\0").split(b"\0"):
        meta, path = row.decode("utf-8").split("\t", 1)
        mode, kind, oid = meta.split()
        require(
            kind == "blob" and mode in ("100644", "100755"),
            "non-file in pinned candidate",
        )
        if driver and not (
            path
            in (
                "nanshe.bat",
                "scripts/windows/nanshe.bat",
                "scripts/windows/nanshe_evidence_inputs.py",
            )
            or path.startswith("integration/nsh2_sdp1/")
        ):
            continue
        item = repo / path
        require(
            item.is_file() and not item.is_symlink(), "missing or redirected source"
        )
        data = item.read_bytes()
        # Support the Windows text checkout of the same committed bytes.
        require(
            blob(data) == oid
            or (b"\0" not in data and blob(data.replace(b"\r\n", b"\n")) == oid),
            "tracked bytes differ from candidate",
        )
        files.add(path)
    if not driver:
        for item in repo.rglob("*"):
            rel = item.relative_to(repo)
            if rel.parts[0] != ".git":
                require(
                    not item.is_symlink()
                    and (item.is_dir() or rel.as_posix() in files),
                    "unexpected build input in isolated tree",
                )
    print("Verified", len(files), "tracked inputs", tree)
    return tree


def stage(gate, source, target, pin, name):
    """No update to the supplied checkout, refs, config, index or worktree list."""
    rev, tree = pin
    gate.begin(name + "-discovery", "resolve local Git object store")
    if not local(source / ".git") or not (source / ".git").exists():
        raise Missing(name + " local source checkout unavailable")
    output = git(
        gate,
        source,
        name + "-object",
        "rev-parse",
        "--verify",
        rev + "^{tree}",
        probe=True,
    )
    if output is None:
        raise Missing(name + " commit missing from local Git objects")
    require(output.strip().decode("ascii") == tree, "candidate tree mismatch")
    objects = git(
        gate,
        source,
        name + "-object-root",
        "rev-parse",
        "--path-format=absolute",
        "--git-path",
        "objects",
    )
    db = Path(objects.rstrip(b"\r\n").decode("utf-8"))
    require(
        local(db) and db.is_dir() and not any(x in str(db) for x in "\r\n"),
        "invalid local object directory",
    )
    target.mkdir()
    git(gate, target, name + "-init", "init", "--template=", "-q")
    (target / ".git/objects/info/alternates").write_bytes(
        (db.as_posix() + "\n").encode()
    )
    (target / ".git/shallow").write_bytes((rev + "\n").encode("ascii"))
    git(gate, target, name + "-head", "update-ref", "--no-deref", "HEAD", rev)
    git(gate, target, name + "-index", "read-tree", rev)
    git(
        gate,
        target,
        name + "-export",
        "-c",
        "core.longpaths=true",
        "-c",
        "core.autocrlf=false",
        "checkout-index",
        "--all",
    )
    exact(gate, name + "-preflight", target, pin)


def imgui_root(repo):
    if os.getenv("VCCC_IMGUI_DIR"):
        return Path(os.environ["VCCC_IMGUI_DIR"])
    if os.getenv("VCCC_SALIX_STUDIO_ROOT"):
        return Path(os.environ["VCCC_SALIX_STUDIO_ROOT"]) / "vendor/imgui"
    cache = repo / "build/windows-debug/CMakeCache.txt"
    if local(cache) and cache.is_file() and cache.stat().st_size < 4 << 20:
        dirs = re.findall(
            r"^VCCC_IMGUI_DIR:[^=]+=(.+)$",
            cache.read_text(encoding="utf-8"),
            re.MULTILINE,
        )
        if len(dirs) == 1 and Path(dirs[0]).is_absolute():
            return Path(dirs[0])
    return repo.parent / "SalixGameStudio/vendor/imgui"


def imgui(gate, vccc, dest, source=None):
    gate.begin(
        "imgui-preflight" if source else "imgui-postflight",
        "verify 14 pinned ImGui objects",
    )
    inv = re.findall(
        r'vccc_check_imgui\("([^"]+)" "([a-f0-9]{40})"\)',
        (vccc / "CMakeLists.txt").read_text(encoding="utf-8"),
    )
    require(len(inv) == len(dict(inv)) == 14, "invalid VCCC ImGui inventory")
    if source is not None:
        if not local(source) or not source.is_dir():
            raise Missing(
                "VCCC ImGui dependency missing from configured or sibling source"
            )
        dest.mkdir()
    for file, expected in inv:
        p = dest / file
        if source is not None:
            f = source / file
            if not local(f) or not f.is_file():
                raise Missing("VCCC ImGui dependency incomplete")
            require(f.stat().st_size <= 8 << 20, "invalid ImGui size")
            data = f.read_bytes()
            if blob(data) != expected:
                data = data.replace(b"\r\n", b"\n")
            require(blob(data) == expected, "ImGui bytes differ from VCCC pin")
            p.parent.mkdir(exist_ok=True)
            with p.open("xb") as out:
                out.write(data)
        require(
            not p.is_symlink() and blob(p.read_bytes()) == expected,
            "ImGui readback mismatch",
        )
        print("ImGui", expected, file)
    require(sum(p.is_file() for p in dest.rglob("*")) == 14, "unexpected ImGui file")

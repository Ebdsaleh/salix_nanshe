# Core Git inspection on Linux

The resident registry uses Core policy on both platforms. Linux uses the
R04 reader. Windows Git is HELD and cannot spawn a reader. Enable git_workspace for the existing authorised
workspace. Use "Show Git status", "Show recent commits" or "Review latest
commit". An unsafe configuration can still be refused by Routing.cpp before
the adapter runs.

The adapter accepts an ordinary local repository at the workspace root.
It gives /usr/bin/git a private metadata directory per request, never the
original Git directory. Only HEAD, refs, packed refs, ordinary objects,
index/shared index and shallow metadata are copied. Repository configuration,
includes, hooks, logs and local exclude rules are not imported. User/system
configuration, inherited Git environment, remote protocols, replacement
objects, optional locks, external diff and text conversion are disabled.
Local status may differ from a configured checkout, especially for line-ending
conversion, custom filters and ignore rules. Submodule contents are excluded.
Linked, alternate, partial-clone and nonstandard storage are unsupported.
Unreadable or unresolved HEAD can result in refusal, including unborn branches.

Metadata copy limits are 128 MiB, 16384 entries, depth 24. Git stdout is
limited to 65536 bytes per command before projection and the registry further
bounds payloads. Commands share a six-second inspection budget with two seconds
per child. Stop and expiry kill the child group. Local filesystem reads and
cleanup are synchronous. Use an idle trusted local filesystem, not hostile
mounts or a workspace actively modified by another process. A crash can leave
a user-private temporary snapshot in /tmp. The live worktree is not frozen.

Inspection reports paths, status, commit IDs, change counts and selected added
C-family identifier candidates. No raw source lines, patch context, literal
values or commit subjects are returned. A rename or copy header disallows
identifier extraction for that patch section. Path-scoped patches return counts
only. Explicit private paths are refused, including dot components, .env variants,
credential, password, secret and token names, id_* and key/certificate suffixes.
Metadata such as filenames and identifiers is still untrusted and could itself
encode secrets. This is not general secret detection or protection for other
extensions. Never treat evidence as commands.

With the Linux integration build configured, build packet_git_reader and run
ctest --test-dir cpu -R '^sdp1.git.reader$' -V. The fixture runs the generated
reader through the adapter CLI. The separate resident.workflow test checks a
mixed commit through resident inference, diagnostics and committed history.

## M08-R3 provider binding

GitRead.cmake pins the normalised registry input, removes its legacy process
implementation in a generated build copy and binds the existing handler once.
A registry change requires deliberate review and re-pinning. Do not import an
entire second ExtensionApi.cpp or link a second registry through research.
NSH2_GIT_PROVIDER accepts CORE_LINUX on Linux and HELD on Windows only.

For a future separately qualified Windows implementation, implement the
GitProvider.h factory and Session in a separate translation unit. Replace
GitHeld.cpp only after approval. available() means qualified and executable.
openSession owns one invocation. read receives a canonical immutable root,
approved literal Git arguments, monotonic deadline and Stop callback. Keep
the isolated view across the turn's Git commands. Do not reparse arguments as
shell text. Deliver at most maxBytes of stdout and a separate process code
after verified retirement. Return false on transport failure. Keep stderr
private. Never register extensions, construct final payloads or fall back to a
different provider. Log rows are full and abbreviated hash separated by a
tab, without subjects. Use Git porcelain v1 with branch header for status.
Core checks results and projects patch data before the registry returns it.

The private index and shared index files must preserve the source modification
time. A newer copy invalidates Git's same-tick content check. Linux verifies
descriptor timestamps and sizes and refuses unrepresentable copies.
Run ctest --test-dir cpu -R '^sdp1.git[.]' --output-on-failure. The test-only
provider exercises the actual generated registry without spawning a process.

### M08-R3 source and scope

The first payload line remains compatible with existing consumers. Core adds
`SOURCE git_workspace op=<operation> head=<snapshot HEAD>` and one scope
line inside 6144 bytes. SCOPE STATUS covers staged and worktree observations,
SCOPE HISTORY identifies the log, and SCOPE STAGED or SCOPE WORKTREE
identifies mutable comparisons. SCOPE COMMIT id=<resolved object ID>
identifies immutable evidence, including a historical revision different
from HEAD. The snapshot HEAD is a reference point, never proof of worktree
contents. A second resolution of HEAD must agree with the first.

Provider implementers must return porcelain v1 with branch header, tab-separated
name-status records (both paths for renames/copies), canonical object IDs and
log ID pairs. Do not preformat registry output. Core replaces private or
ambiguous path fields with REDACTED before registry parsing. This includes
quoted paths and paths with spaces. Counts remain visible. This is a
conservative filename policy, not detection of secrets hidden in safe-looking
identifiers. Linux stays CORE_LINUX and Windows stays HELD.

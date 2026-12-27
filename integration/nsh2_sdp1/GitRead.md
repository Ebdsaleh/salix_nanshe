# Core Git inspection on Linux

This policy applies to the temporary GitRead.cmake resident backend, not the
separate Windows registry. Enable git_workspace for the existing authorised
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

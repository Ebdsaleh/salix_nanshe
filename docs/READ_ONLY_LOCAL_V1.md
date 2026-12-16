# Nanshe READ v1 — explicitly allowlisted local text excerpt

Date: 16 December 2026 (Australia/Brisbane).
Status: source candidate; owner-native validation PENDING.
Scope: one foreground read-only file excerpt; no model tool broker.

## Runnable operator command

After a Windows build, from the existing test checkout in x64 Developer CMD:

    call scripts\windows\nanshe.bat read-file "%CD%" "README.md"

The first argument is the EXPLICIT directory allowlist. The second is
a relative file name inside it. The tool displays the relative source
path, byte count, and numbered LINE 1 / LINE 2 excerpts. A model, file,
or webpage cannot choose further paths or execute tools through this CLI.

## Security and boundaries

- One selected root and one relative path. No default home-directory
  access, recursive search, shell execution, network or filesystem writes.
- Root and final file are checked by Windows HANDLEs, not merely
  string canonicalization. The file's final resolved HANDLE path must be
  strictly inside the root's final resolved HANDLE path at a directory
  separator boundary. Reparse-point root/final files are rejected, as
  are intermediate junction/symlink escapes discovered by final path.
- Reject dot segments, absolute paths, alternate data streams, empty
  components, trailing dots/spaces, and invalid Windows metacharacters.
- Only existing ordinary text files, up to 16,384 read bytes; strict
  UTF-8 and no NUL, ESC, DEL or forbidden control bytes. CR must occur
  as CRLF. Output is bounded to 80 lines and 240 bytes per displayed
  line, with explicit truncation markers. No file data is executed.
- Fixed reject categories do not print Windows API errors or contents.
  A too-broad root chosen by the operator can still expose sensitive
  data; the operator must select a suitable directory allowlist.
  Files can change while being read; snapshot semantics are not claimed.

## Validation

One Windows CTest invokes the actual reader on synthetic ordinary,
nested, traversal, sibling-prefix, drive-absolute, alternate-stream,
oversized and control-character fixtures. A symlink escape negative
fixture is run if Windows permits link creation; a skip is reported
explicitly. Model-free tests cannot establish a real ERIDU READ demo.
After native CTests pass, execute the command on the real repo README,
retain its line references as separate developer evidence, and extend
READ toward bounded list/search and authorised GitHub retrieval.
No automatic model tool execution or independent security acceptance.


## Explicit single-file FIND (same authority, same limits)

The following form searches exactly one operator-selected file without
expanding the root or allowing autonomous model tool execution:

    call scripts\\windows\\nanshe.bat find-file "%CD%" "README.md" "Granite"

The search term is a **case-sensitive literal**, not a regex or glob,
and must contain 1–96 printable ASCII characters. The tool still opens
and verifies the same Windows file handles, caps files at 16,384 bytes,
and prints line references for up to 20 matching lines. It can find text
beyond the 80-line excerpt cap; an overflow is explicitly marked.
Both read and find now truncate long line displays at valid UTF-8 code
point boundaries rather than mid-sequence. Native fixture additions
exercise C++ angle brackets, absent literals, denied paths, control
characters, line 85, match caps and UTF-8 boundary truncation. The
source revision is unverified on ERIDU until the next native run.

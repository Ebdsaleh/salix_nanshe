# ConversationSessions v1: model-free bounded session registry

Status: new source candidate, 16 December 2026. Native ERIDU acceptance
still required. Parent source a2e1da9 passed 93/93 CPU model CTests.

This C++17 registry maps monotonically increasing 64-bit session IDs to
independent ConversationHistory instances. One coordinator must own it:
this class is **not thread-safe**. IDs are handles, not authorization or
client authentication. No model, KV cache, inference worker, socket,
filesystem, persistence or background listener is connected here.

Rules: 1–32 active sessions (default 8); reuse the history byte/pair/UTF-8
limits; reject opening at capacity (never silently evict a session);
close releases capacity and permanently invalidates its ID; later opens
never reuse IDs. Unknown/closed IDs cannot read, append, reset or discard,
and unsuccessful snapshots leave the output vector unchanged. Clearing
one session must not affect another. IDs exhaust permanently on uint64
wraparound. Per-session history still rejects a second pending user turn
and atomically preserves prior state on failed append.

Twelve new nanshe.sessions.* CTests cover creation, independent history,
pending isolation, capacity, stale IDs, ID non-reuse, reclamation,
eviction isolation, reset isolation, unknown-ID atomicity, invalid
limits and malformed UTF-8. Expected Windows counts: **105 CPU-model**
or **102 normal no-model** CTests. These are only expected counts until
the exact new revision is compiled and tested on ERIDU.

Native gate:
    call scripts\windows\nanshe.bat sync-model

Review the per-run console and ZIP evidence together, keep PR #1 draft
and unmerged. Future work: explicit owner identity, worker/session
coordination, token-aware prompts and orderly daemon lifecycle. Never
assume this model-free registry establishes a safe persistent service.

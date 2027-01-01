# Conversation history v1 - deterministic model-free boundary

Status: **SOURCE CANDIDATE / MSVC pending** (15 December 2026)
Purpose: prevent listener state, prompt history, and llama.cpp context from
becoming the same unbounded mutable object again.

## Scope

`src/core/ConversationHistory.h/.cpp` stores a bounded sequence of
`User` and `Assistant` messages. The portable C++17 code has no
Windows/OpenBSD headers, sockets, llama.cpp types, model file paths, tools,
thread creation or persistence. It is NOT yet connected to the Granite
formatter or named-pipe loopback. It is a thread-confined data object:
the future inference/session coordinator, not this class, must serialize
access and own the object's lifetime. No claims of thread safety.

State: empty -> pending user -> complete user/assistant pair -> next user.
An assistant cannot be appended without a pending user; another user cannot
replace an unanswered one. Failed writes preserve previously accepted state.
`discard_pending()` removes an unanswered user after a generation failure
or cancelled request. `clear()` empties this particular instance.

Default caps: 4 complete pairs, 1024 UTF-8 bytes per message and 2048 total
stored message bytes. Callers can select custom bounds subject to fixed
hard maxima (16 pairs, 4096 bytes/message, 65536 bytes total). The caps
are measured in **bytes**, not UTF-8 code points or model tokens. Accepted
input must be valid UTF-8 without NUL, ESC or control characters other
than tab/CR/LF. This is a data-integrity policy, not a complete prompt
injection or security filter.

When capacity is exceeded, the oldest **complete** user/assistant pairs
are evicted transactionally. It never silently drops half of an old pair,
changes a pending user or commits an oversized assistant response.
The `snapshot()` API copies messages rather than returning references
that can outlive mutation. Individual instances do not share state.

## Deterministic contracts

Twelve CTests in `nanshe.history.*`: first_pair, three_turns,
pending_reject, assistant_without_user, discard_pending, pair_eviction,
byte_eviction, failure_atomic, utf8_valid, utf8_invalid,
reset_isolation, and bad_limits.

All twelve were **LOCALLY** compiled and run on a Linux C++17 GCC toolchain
using `-Wall -Wextra -Wpedantic -Werror`; their published file Git blobs
were verified identical to the local tested source before registering CMake.
This is a useful static/portable precheck, but is NOT owner-native ERIDU
MSVC evidence. After this commit the optional CPU model build is expected
to register **59 Windows CTests** (prior owner-native 47 plus 12 history),
and ordinary Windows `full` should register **56** (previous 44 plus 12).

## Explicitly deferred

This class does not allocate session identifiers, persist transcripts,
format prompts for Granite, budget token context, schedule work, cancel
a llama.cpp decode or implement a socket listener. A future separately
tested coordinator must own per-session histories, limit active sessions,
serialize inference/context access, enforce time budgets and hold
engine resources until in-flight work is resolved. The previous OpenBSD
daemon loop still needs stop/wakeup and worker separation.

No automatic model-backed service, agent tools, CUDA installation or cloud
endpoint is introduced by this checkpoint.

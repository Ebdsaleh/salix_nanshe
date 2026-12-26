# Granite Conversation Demo v1 — real local-first talk

Date: 16 December 2026 (Brisbane).
Status: Source committed on test, pending ERIDU MSVC and real GGUF validation.

## Baseline and scope

The last accepted owner-native CPU-model suite at 2337c798 passed 105/105
CTests, including twelve bounded session identity/isolation regressions.
This source candidate adds five portable role-formatting scenarios, one
pinned llama.cpp multi-turn template conformance CTest, and one
no-model worker recovery CTest: expected 112 model CPU CTests.

A new GraniteConversationEngine runs as the sole IEngine owned by an
InferenceWorker. Its conversation history is in that single worker, not
a multi-client coordinator; the separately tested ConversationSessions
registry is NOT yet bound to client identities. No persistent daemon,
network, files, tools, VCCC GUI, GPU, model download or cloud service.

## Native gate and real interactive trial

In the clean test checkout on ERIDU VS2022 x64 Developer CMD:

    call scripts\windows\nanshe.bat sync-model

Require an exact new test HEAD, MSVC compile/link, 112/112 CTests and a
same-run integrity-checked console/ZIP bundle. Do not claim native GREEN
until owner evidence proves it. Do not reset/clean away any failing run.

Use the existing privately configured Granite 3.3 2B Q4_K_M GGUF:

    call scripts\windows\nanshe.bat model-conversation active_model

An explicit local file path may be passed instead. Type up to thirty
short questions in a single console, including an early distinctive
word/color and a follow-up asking about it within the recent four
complete turns. Type /exit. Report real turns, actual answers, exit code,
source SHA, model metadata/variant, failures and measured resource use
when observed. This functional demonstration is a separate acceptance
gate from model-free and no-model CTests.

## Runtime contract and limitations

- One foreground CPU model, four model threads, one worker, one local
  session, bounded 1024-byte input, four complete pairs, 4096 total
  history bytes and at most 128 generated tokens per turn.
- Strict Granite 3.3 model metadata and pinned-template equality for
  each prompt. Prior messages are explicitly role-encoded. KV is cleared
  each request and prompt replay provides bounded conversational context;
  no restart recovery or context summarization is claimed.
- If tokenization would exceed the 2048-token model context, oldest
  complete pairs may be omitted from a temporary inference prompt.
  This cannot guarantee recall of the first of thirty turns. The newest
  user turn is preserved in all attempted prompts.
- A failed request restores the previous history even if provisional
  admission had evicted an old pair. Legacy Llama_Engine errors are
  identified by "Error: " prefix until typed engine results are added.
  Genuine answers starting with that text can be rejected.
- Existing Granite text profile rejects any literal '<' in source,
  including code examples and model replies, to avoid special token
  injection. This is a known usability limitation, not complete
  prompt-injection protection.
- Active model inference cannot be interrupted or assigned a hard
  deadline. A stalled decode may hold the worker and block join forever;
  pending cancellation does not fix active cancellation. Console /exit
  is handled between completed turns, not while decoding.
- No privileged tool permissions, filesystem access, web requests,
  model agent task assignment or silent history persistence exists.
  Never use this prototype for secrets or unattended production tasks.

## Next direction after verified TALK

Demonstrate 20–30 genuine user/assistant exchanges and appropriate
recent-context recall. Then implement the owner's READ milestone:
allowlisted bounded local file and authorised GitHub retrieval with
source and revision references, followed by sourced RESEARCH. Keep all
private developer evidence and handoff publication separate from the
public source repository; PR #1 remains draft and unmerged.

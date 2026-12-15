# Granite 3.3 text-only single-turn instruction profile v1

Status: source candidate; exact-source native MSVC and GGUF tests pending.

## Model and evidence

The user-supplied Granite 3.3 2B Instruct Q4_K_M GGUF has already loaded and
generated one raw response on ERIDU CPU through `nanshe model-probe` at
`82920d7`. That runtime output identified model architecture `granite`,
basename `granite-3.3`, and included a Jinja `tokenizer.chat_template`.
This file contains model metadata and tool/document branches, but our pinned
`llama_chat_apply_template` is not a general Jinja renderer. The pinned
`llama-chat.cpp` contains an explicit Granite 3.x **text-only** formatter.
IBM's Granite documentation uses the same role, end-of-role and end-of-text
delimiters; its official 3.3 template supports more modes than this profile.

- IBM Granite documentation: https://www.ibm.com/granite/docs/use-cases/prompt-engineering
- Granite 3.3 2B template reference: https://huggingface.co/ibm-granite/granite-3.3-2b-instruct/discussions/4/files
- Source of actual pinned limited formatter:
  `vendor/llama-cpp/src/llama-chat.cpp`.

## Deliberate subset

For **one explicit system message** and **one user message**, no tools,
documents, controls, assistant history, or reasoning mode, the validated
expected prompt is:

```text
<|start_of_role|>system<|end_of_role|>{SYSTEM}<|end_of_text|>
<|start_of_role|>user<|end_of_role|>{USER}<|end_of_text|>
<|start_of_role|>assistant<|end_of_role|>
```

The two complete role records end in a literal LF. The last assistant prefix
has no trailing LF or end token; the model generates the response next.
`SYSTEM` is the application's explicit fixed string, not the dynamic
timestamp/default system text used when an IBM template receives no system
message. We do **not** claim to render the full model-supplied Jinja.

The pure formatter enforces 1024 user bytes, 512 system bytes, 2048 formatted
bytes, rejects embedded NUL and literal `<` in system or user text, and
leaves the output unchanged on failure. This conservative policy prevents
string-form model control tokens from being smuggled into a prompt that is
tokenized with `parse_special=true`. It will need a more flexible tokenizer
boundary strategy before free-form developer code snippets are supported.

The llama bridge refuses a model unless GGUF metadata has
`general.architecture=granite` and `general.basename=granite-3.3`, and its
chat template exposes the requisite role/termination markers. The actual
formatted text must match the pinned built-in `granite` formatter byte for
byte. Unexpected formats fail explicitly with no silent fallback to raw
completion or an unrelated model template.

## Tests and gates

- Ten vendor-independent formatting CTests (including boundaries, UTF-8
  preservation, control-token injection and metadata rejection).
- Optional CPU llama.cpp build additionally runs the original unavailable
  model test and a **model-free builtin-format equivalence** test.
- Normal Windows build: 41 total CTests (31 prior accepted + ten format).
- Opt-in CPU model build: 43 total CTests (31 prior + ten + two llama checks).

No native execution is yet claimed for this source. After a 43/43 CTest GREEN
and successful MSVC build on ERIDU, run the real one-turn `model-chat` probe
using the existing trusted local Granite GGUF. Record source SHA, complete
output and failure/exit status. Native model-format runtime success is a
separate acceptance gate. Interactive chat, session memory, model-backed
Windows named pipe, cancellation/streaming, tools, elevated privileges and
remote/cloud access are all out of scope.

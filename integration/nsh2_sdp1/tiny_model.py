"""Test data only. Write a one-block, untrained GGUF for llama.cpp CPU conformance.

No external tokenizer, weights, downloads or Python packages. The two nonzero
projections select a single printable token, then EOG. All attention and FFN
weights are zero. This exercises model loading, templating, prefill and actual
sampling. It cannot establish answer quality or production model compatibility.
"""

import struct


def string(value):
    raw = value.encode()
    return struct.pack("<Q", len(raw)) + raw


def write(path, arch, context=2048, *, repeat=False, invalid_output=False, chain=()):
    # Standard GPT-2 mapping of byte values to reversible unicode symbols.
    visible = set(range(33, 127)) | set(range(161, 173)) | set(range(174, 256))
    other = iter(range(256, 512))
    tokens = [chr(i if i in visible else next(other)) for i in range(256)]
    eos = len(tokens)
    tokens += [
        "<|endoftext|>",
        "<|im_start|>",
        "<|im_end|>",
        "<|start_of_role|>",
        "<|end_of_role|>",
        "<|end_of_text|>",
    ]
    start = len(tokens)
    tokens.extend(chain)
    template = (
        "system user assistant <|start_of_role|><|end_of_role|><|end_of_text|>"
        if arch == "granite"
        else "<|im_start|>{{ message }}<|im_end|>"
    )
    meta = []

    def add(key, kind, value):
        meta.append(string(key) + struct.pack("<I", kind) + value)

    def number(key, value):
        add(key, 4, struct.pack("<I", value))

    def scalar(key, value):
        add(arch + "." + key, 6, struct.pack("<f", value))

    add("general.name", 8, string("Untrained Nanshe CPU test"))
    add("general.architecture", 8, string(arch))
    add("general.basename", 8, string("granite-3.3" if arch == "granite" else "qwen2"))
    d = 32
    for key, n in [
        ("context_length", context),
        ("embedding_length", d),
        ("block_count", 1),
        ("feed_forward_length", d),
        ("attention.head_count", 1),
        ("attention.head_count_kv", 1),
    ]:
        number(arch + "." + key, n)
    scalar("attention.layer_norm_rms_epsilon", 1e-5)
    if arch == "granite":
        scalar("logit_scale", 1)
        scalar("embedding_scale", 1)
        scalar("residual_scale", 1)
        scalar("attention.scale", 1)
    add("tokenizer.ggml.model", 8, string("gpt2"))
    add("tokenizer.ggml.pre", 8, string("gpt-2"))
    add("tokenizer.ggml.tokens", 9, struct.pack("<IQ", 8, len(tokens)) + b"".join(map(string, tokens)))
    add(
        "tokenizer.ggml.token_type",
        9,
        struct.pack("<IQ", 5, len(tokens))
        + b"".join(struct.pack("<i", 1 if i < eos or i >= start else 3) for i in range(len(tokens))),
    )
    add("tokenizer.ggml.merges", 9, struct.pack("<IQ", 8, 0))
    for name in ("bos", "eos"):
        number("tokenizer.ggml." + name + "_token_id", eos)
    add("tokenizer.chat_template", 8, string(template))
    tensors = []
    weights = bytearray()

    def tensor(name, rows=0, fill=0):
        dims = [d, rows] if rows else [d]
        tensors.append(
            string(name)
            + struct.pack("<I", len(dims))
            + b"".join(struct.pack("<Q", i) for i in dims)
            + struct.pack("<IQ", 0, len(weights))
        )
        first = len(weights)
        weights.extend(struct.pack("<f", fill) * d * (rows or 1))
        return first

    embed = tensor("token_embd.weight", len(tokens))
    output = tensor("output.weight", len(tokens))
    if chain:
        # Test-only finite sequence. Greedy sampling selects the one matching
        # signed bit vector. The final embedding predicts the real EOG token.
        assert len(chain) < 16384 and not repeat and not invalid_output
        def code(offset, token, state):
            for bit in range(14):
                value = 1.0 if state & (1 << bit) else -1.0
                struct.pack_into("<f", weights, offset + 4 * (token*d + bit), value)
        for i in range(start):
            code(embed, i, 0)
        for i in range(len(chain)):
            code(output, start+i, i)
            code(embed, start+i, i+1)
        code(output, eos, len(chain))
    else:
        # Exercise the real invalid-output terminal via a non-text control byte.
        chosen = 1 if invalid_output else ord("Z")
        for i in range(len(tokens)):
            struct.pack_into("<f", weights, embed + 4 * (i * d + int(i == chosen and not repeat)), 1)
        struct.pack_into("<f", weights, output + 4 * chosen * d, 1)
        struct.pack_into("<f", weights, output + 4 * (eos * d + 1), 1)
    for name in ("output_norm", "blk.0.attn_norm", "blk.0.ffn_norm"):
        tensor(name + ".weight", fill=1)
    for name in ("attn_q", "attn_k", "attn_v", "attn_output", "ffn_gate", "ffn_up", "ffn_down"):
        tensor("blk.0." + name + ".weight", d)
    if arch == "qwen2":
        for name in ("attn_q", "attn_k", "attn_v"):
            tensor("blk.0." + name + ".bias")
    header = struct.pack("<4sIQQ", b"GGUF", 3, len(tensors), len(meta)) + b"".join(meta + tensors)
    with path.open("xb") as f:
        f.write(header + b"\0" * (-len(header) % 32) + weights)

# Offline resident chat for Linux

Run from the Nanshe repository root. Use a CPU build, Python 3.9 or later, and a Linux kernel with pidfd support. This experimental local launcher takes no network connections and downloads nothing.

```bash
cmake -G Ninja -S integration/nsh2_sdp1 -B build/chat -DCMAKE_BUILD_TYPE=Debug -DGGML_NATIVE=OFF -DNANSHE_ENABLE_LLAMA=ON -DNANSHE_ENABLE_NET=OFF -DNANSHE_CUDA_BUILD=OFF
cmake --build build/chat --parallel 6
python3 -B integration/nsh2_sdp1/resident_demo.py build/chat/nanshe-packet
```

The demo generates tiny synthetic Granite and Qwen fixtures, runs real CPU decode, sends Stop, verifies cancellation and restart, and checks resource retirement. Repeated Z output is intentional. For interactive use set MODEL to a compatible local GGUF path. Select granite or qwen4 explicitly. Use a different private directory and nonzero 32-character lowercase hex key for each conversation.

```bash
python3 -B integration/nsh2_sdp1/resident.py build/chat/nanshe-packet "$HOME/.nanshe-chat" 1a2b3c4d5e6f708192a3b4c5d6e7f809 granite "$MODEL"
```

Enter a prompt up to 1024 UTF-8 bytes. Ctrl+C requests cancellation during generation. The command `/cancel some prompt` requests Stop immediately after acceptance. A racing completion can still win. `/quit` exits. Keep the latest printed pin separately. To restart, append `--pin` and the last verified 64-character digest to the same command. A missing or stale pin fails closed. The private SDP1 history is plaintext and bounded to four committed pairs. Never trust an unconfirmed file as its own rollback pin.

## Service boundaries

The controller starts a single resident process with a private inherited sequenced-packet supervision socket and up to 16 inherited one-shot channels. Each turn has fresh peer checks, Hello, Caps, Session, correlation and SDP1 Prompt, followed by Accepted, optional Cancel and CancelAck, SDP1 Body, Final, Ack and directional EOF as applicable. The experimental 0x30 wire contract stays unchanged. The resident service stays offline on CPU. It yields idle capacity when another controller queues. Idle input is limited to 59 seconds and the engine checks a ten-minute residence limit between requests. An active turn retains existing protocol deadlines.

The private launcher requests the next channel with N and ends with Q. Y indicates idle yield. P carries a correlated SDP1 text prefix directly from generation. Prefixes can be coalesced or dropped under backpressure. They are provisional, never commands or committed history. D reports the model load serial and unload count after transcript settlement. This launcher control channel is Linux-only and is not a VCCC wire extension. A positive commit requires a completed result, valid receipt, worker retirement and independently verified snapshot. Interrupted publication remains uncertain.

For automation, redirected output is JSON Lines. Process ready, accepted, preview and terminal events in order. Render preview deltas as passive text. Replace them with terminal text and use only the terminal committed flag and pin for history. Stop on error, blocked, unexpected EOF or missing terminal. Diagnostics may appear on stderr. Do not send private prompts or snapshots to evidence logs.

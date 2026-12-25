# Windows pairing guide for the experimental NSH2 and SDP1 target

Build this directory as a standalone CMake project. The shipping builds and NSH1 stay unchanged. The [B01 wire table](README.md#experimental-compatibility-decision), [golden bytes](golden.json) and [generator](golden.py) remain the compatibility baseline. Use exactly 0x30. There are no new fields or fallback modes. The Windows transport and mask still require native verification and approval.

## Launch

Use WinLaunch.cpp and WinVcccPort.h as the reference for one direct, supervised launch per turn. The client chooses every launch parameter outside the conversation. It must trust the installed executable, launcher, model, route, network consent and history pin. The two processes do not share a model, application state or an NSH1 side channel. They share a local operating system trust boundary. No public listener is installed.

```text
nanshe-packet.exe --windows DIRECTORY KEY PREVIOUS ROUTE NETWORK BACKEND LAUNCH_ID PARENT_HANDLE [GGUF [--startup-v1]] [LIMITS...]
```

* DIRECTORY is an absolute local fixed-drive path without a trailing separator, at most 210 UTF-16 units. Use an empty, fresh, private directory per child. Store(path, true) creates and checks one below an existing private parent. The reference launcher uses the user's local temporary folder. Do not use a junction, shared directory or UNC path.
* KEY and LAUNCH_ID are distinct purposes. KEY is the stable nonzero lowercase 32-hex conversation key. LAUNCH_ID is a fresh, nonzero 128-bit random lowercase hex value, never a credential.
* PREVIOUS is new or supply: followed immediately by the trusted 64-hex SHA-256 of the last committed snapshot. The latter requires Context on this connection. A bare pin instead reopens that exact file in an existing store. The supervised adapter always uses fresh destinations.
* ROUTE is chat, search-open-first or page. NETWORK is offline by default. The controller must pass the explicit word. For a research route only, scripted requires the fixture and online requires a model plus intentional approval of the search and first result or the specific URL. BACKEND is fixture, granite or qwen4. Both model profiles require an absolute GGUF path and NANSHE_ENABLE_LLAMA=ON. See [service v1](Service-v1.md) for optional local limits and build discovery. Load occurs before Hello. No network or model option can be supplied by a packet.
* PARENT_HANDLE is an inherited real handle to the launcher in unsigned decimal. Duplicate the current-process pseudo-handle with only PROCESS_QUERY_LIMITED_INFORMATION and SYNCHRONIZE. Use CreateProcessW with an absolute application path and a one-entry PROC_THREAD_ATTRIBUTE_HANDLE_LIST. Keep the child process handle through exit. The child clears inheritance, matches the recorded parent PID and checks the live process handle. Each side compares user SID, logon authentication ID and Windows session ID. Do not allow other launches to inherit the temporary handle.

## Supervise model startup

Use the [local startup contract](Service-v1.md#local-startup-supervision-v1) after confirming the dedicated discovery response. Rebuild the adapter with the matching headers. Set `Options::supervised=true` for a trusted model and select `policy.qwen`, `policy.gpuLayers`, `policy.modelMiB`, `policy.ramMiB`, `policy.loadMs`, `policy.threads` and `policy.tokens` locally. Defaults keep the original fixture interface. Existing clients may continue with unsupervised launch and generic startup errors.

The reference Child creates a non-inheritable, owner-only delete-on-close permit named `.startup` in the fresh private directory. The endpoint checks it during loading and refuses missing, linked, reparse or incorrectly protected files. It confers no peer or packet authority. Only the original parent handle is inherited. A live permit does not replace the process identity, pipe DACL or transcript checks.

On a worker thread use `Child::connect(absoluteLimit, &stop)` with a live atomic boolean or use the reference VcccPort. Latch `requestStartupStop()` on that port only while authenticating a model. Keep the object alive until the worker returns. A failure, cancellation or timeout closes the permit. A successful authenticated connection releases it after startup. If Stop crosses readiness, withhold an unsent prompt or use ordinary ticket-bound cancellation after Accepted. No acknowledgement is generated for a startup stop. Read `failure()` on the worker after a rejected exchange. Treat a process still unconfirmed after the 250 ms diagnostic wait as quarantined. Destruction allows another bounded second for cooperative exit. No termination privilege or additional control transport is required.

Model-enabled builds register a synthetic CPU startup witness. With the client checkout they also register the non-fixture journal pairing test. These extra tests are separate from historical model-free acceptance.

## Bind the live processes before Hello

Each receiver creates its server first. The endpoint creates `\\.\pipe\SalixNanshe-B02-<LAUNCH_ID>-c2s`. The controller creates the corresponding `-s2c` server. Each then opens the other as a client, completes its own server connection and checks the kernel client and server PIDs on the appropriate handles against the held live peer. Both channels are mandatory for one session. No Linux bootstrap byte is used. The adapter allows 5 seconds to bind a fixture and 120 seconds for model startup at the controller. The endpoint allows 5 seconds after load. Profile 1 deadlines apply after binding.

Use one instance, first-instance exclusivity, local clients only, overlapped message-mode servers, a protected single-user DACL with an exact 0x00100083 allow ACE, and identification-level SQOS on client opens using the same specific mask. The servers are duplex for this access mapping. Each server handle only receives. Each client handle only writes. No generic client write, pipe creation grant, impersonation, reconnect, inherited pipe handle or transfer of pipe handles. A process handle authenticates a live local peer in this trust model. A compromised account, binary substitution or handle theft remain outside it. Packet integrity provides neither identity nor encryption.

One WriteFile message carries exactly one unchanged frame. Read into a bounded buffer. Maximum total message sizes are 73,840 for Context, 1,122 for regular inbound frames and 16,482 for responses. Reject partial, oversized, zero-byte and trailing records. No silence, wait timeout or peer exit counts as End. On I/O timeout, cancel the specific operation and retain its storage through completion.

1. After the complete Final write the endpoint closes only its client write handle. Continue reading the reverse direction. The controller requires a valid terminal, drained messages and a fresh ReadFile returning ERROR_BROKEN_PIPE with no data while the child is alive. Only then send Ack.
2. After writing Ack, close only the controller's client write handle. The endpoint requires the same positive read result with the launcher alive. Earlier valid controls crossing the seal consume their input sequences without rewriting Final. A timeout or extra message fails the receipt.
3. A Completed result becomes a durable candidate only after valid receipt and same-ticket worker retirement. The parent requires exit 0 and an independently matched snapshot before promoting a pair. A valid non-Completed exchange ends with exit 0 and no new snapshot. Transport rejection exits 2. Preserve observed Final on later loss and mark the receipt uncertain. No automatic retries. On a stuck model, bound the caller's wait and quarantine the child and store. Never force termination, unload or infer retirement from a timeout.

## Storage and tests

The Windows store verifies each component using held handles. It rejects reparse points, multi-link files, other owners, unexpected grants and concurrent writers. It uses an exclusive delete-on-close lock, new private temporary file, file flush, same-directory write-through replacement and exact readback. The controller holds the trusted pin independently. The four-pair, 72 KiB CTX1 format and validation are shared with Linux. Files are plaintext. Keep them out of logs. A power interruption or uncertain receipt calls for reconciliation against the independent journal.

The following is the interface reference for a future admitted run. A native request requires a READY G0–G7 certificate. The B02 owner-native failure remains open. The driver takes two full commit IDs from a clean, pinned checkout in an x64 Visual Studio Developer Command Prompt.

```bat
python -B integration\nsh2_sdp1\eridu.py NANSHE_SHA VCCC_SHA --fetch-vccc
```

The driver checks the Nanshe pin before and after, reads only pinned VCCC blobs from a sibling VirtualCompanyCommandCentre repository or --vccc-root, and with --fetch-vccc can fetch a missing commit into temporary storage. This flag concerns Git only. Tests never use live research or model weights. The driver creates a fresh Ninja build, requires all 11 tests, checks the JUnit inventory and retains a unique local evidence ZIP and companion on either outcome. The optional packet_pair program uses the real VCCC client, codec, journal and exchange code with an in-memory test backing for VCCC. It verifies the endpoint's on-disk readback and fresh process restart. This does not exercise an installed desktop, persistent VCCC storage or the GUI.

For a direct pairing build, configure this directory with -DNANSHE_ENABLE_NET=ON and -DVCCC_CLIENT_ROOT pointing to the pinned checkout, build, then run CTest with --output-on-failure -V. For model use, also set -DNANSHE_ENABLE_LLAMA=ON and supply a trusted local path in Options::model. Every registered journey still uses the deterministic fixture. WinWitness.cpp exercises the native boundary even without the optional external client. Gate tests verify the acceptance parser independently.

### Evidence delivery

The last console block shows the result, failed stages in order, the sanitized command, exit or interruption status, recognized diagnostic fields and failed or incomplete test names where available. A second failure in source verification cannot replace the first one. A platform refusal, invalid invocation, missing dependency or interrupted child also produces a RED record. The driver uses exit 0 for verified success, 1 for failure, 2 for invalid arguments and 130 for interruption.

The block includes the absolute ZIP path on a line by itself, its folder, the SHA-256 digest and the adjacent checksum path. To share evidence voluntarily, choose **+ → Add files** in the developer conversation, paste the entire ZIP path into **File name** and choose **Open**. The ZIP alone contains the complete evidence. Leave the companion beside it locally for the VCCC reader. No extraction, second terminal command, credential setup or automatic upload is involved. The Git fetch option only retrieves the pinned client source.

The ZIP contains a UTF-8 gate.txt and, whenever produced, the sanitized ctest.xml. The JSON manifest in the ZIP comment covers every member by name, byte count and SHA-256. This preserves the VCCC two-member success contract. Before reporting success the driver checks the inventory, manifest, lengths, CRCs, exact member bytes, archive digest and companion from disk. These checks establish integrity, not authorship. Keep the evidence private. The transcript includes UTC time, source pins, available trees, tool versions, driver and executable hashes, command arguments with private locations replaced, per-stage exits and both diagnostic streams. Git blob payloads are excluded. Credential masking covers recognized secrets in logs and XML. The console excerpt is bounded independently of the stored logs.

Creation is exclusive. Old bundles and orphaned checksums are never replaced. A delivery fault makes the run RED. Only packaging is retried, with a new name and uncompressed ZIP in the user home or a separate local directory. If both attempts fail, the driver tries to retain the sanitized files and manifest in a private recovery directory and reports the directory or storage failure explicitly. No verified pair is advertised in that case. Forced process termination, power loss or complete loss of writable storage cannot guarantee retention.

The developer CLI tests execute the same eridu.py file in disposable repositories with synthetic CMake targets. Only the test subprocess simulates platform admission or faults. Neither the synthetic successes nor portable test registration count toward the eleven native Windows cases.

## B03 controller and recovery coverage

The experimental wire bytes, test names and external Port methods remain unchanged. One port owns one process. It validates the negotiated control order and session PID, submission order, worker ticket, Stop nonce and sequence, terminal sequence and positive End before allowing a single receipt. The VCCC client independently validates packet contents and the retired snapshot. Protocol errors disconnect both directions. A recorded Cancel requires a receipt sequence above one. A control crossing the seal can advance the receipt without changing Final.

A pending overlapped read survives idle polls. The event, OVERLAPPED and buffer stay together through completion or asynchronous cancellation. Both immediately completed and deferred data operations obtain the completed byte count from GetOverlappedResult. An early client connection is accepted only after the normal PID checks. The pipe still requires the exact protected single-user grant.

The model-free pair test corrupts a returned body, withholds positive End, alters an Ack sequence and corrupts retired bytes at the test boundary. It reopens the VCCC journal and requires uncertainty and no promoted history in each case. The native peer and crash tests use the same explicit single-handle launch path. Acceptance still requires the complete Windows gate.

For developer regression on Linux, configure this directory with NANSHE_ENABLE_LLAMA=OFF, NANSHE_ENABLE_NET=ON and VCCC_CLIENT_ROOT and VCCC_CODEC_ROOT pointing at the frozen client source. Run CTest in the resulting build. The controller tests compile WinPair.cpp and WinWitness.cpp against the existing inherited Linux endpoint through a test-only adapter. The completion tests script kernel responses. Neither exercises Windows APIs. Running recovery.py against a pre-fix Linux endpoint exposes the contradictory receipt defect. This new test cannot identify the original Windows failure.

## B04 driver for the isolated B03 witness

The explicit selector is `nanshe.bat qualify-b03 DRIVER_SHA`. Supply the full lowercase commit of the reviewed launcher in a clean Nanshe checkout. This describes the candidate interface only. Owner admission requires a separate READY certificate. The earlier two-member evidence format, production pairing manifest and historical native RED remain separate.

* Use a trusted VS 2022 x64 Developer Command Prompt with Git, Ninja, CMake and CTest 3.22+, Windows SDK and x64 Python 3.9+. Use a short, local fixed NTFS temp path and a writable Windows Desktop. Exit existing VCCC instances including the tray before the witness. The GUI enforces a single instance.
* The local Nanshe repo must contain 2a18384955eb82857f32592f9f2cff99943824f7. The sibling VirtualCompanyCommandCentre or absolute VCCC_ROOT repo must contain df058bcbaea2a710071f121efa1e8d723b735275. The launcher reads committed objects into isolated roots and compares trees and source bytes. It never fetches, moves branches or registers worktrees. A different launcher HEAD, dirty launcher, changed runtime pin or modified input cannot earn PASS.
* ImGui discovery checks VCCC_IMGUI_DIR, VCCC_SALIX_STUDIO_ROOT/vendor/imgui, the client's build/windows-debug/CMakeCache.txt, then sibling SalixGameStudio/vendor/imgui. Supply the existing 14 pinned files locally. Scripted retrieval is compiled in. The paired fixture uses no GGUF, live HTTP, model synchronization or production activation.
* The same build supplies the eleven Windows tests, seven panel launches, saved-panel inspection and paired GUI. The driver deploys the two verified executables into a temporary copy of the pinned client so its native instance logger can find its original scripts. A private outbox isolates that logger from older Desktop archives. VCCC uses the current user's normal settings and private VCCC-B02-Fixture journal. Use test text only.
* The attended phase has 30 minutes. In Nanshe SDP1 send `remember 732` and then `recall` in the same conversation, waiting for each snapshot confirmation. Check the prior answer appears, then explicitly exit VCCC. A fresh process-bound receipt must show a committed continuation and no uncertainty. No retry or forced termination of the attended application. An unretired GUI keeps its disposable files.
* PASS (0), RED (1), BLOCKED (2) and interrupted RED (130) print diagnostics and the verified ZIP and SHA-256 paths. The primary destination comes from SHGetKnownFolderPath for FOLDERID_Desktop. Only storage is retried. When Desktop is unavailable the run cannot pass and local recovery is labeled explicitly. Missing driver or Python uses the existing CMake publisher with a BLOCKED manifest if PowerShell, CMake and storage are available. Loss of all storage or runtimes can prevent delivery.
* The unique Nanshe-B03 archive includes gate.txt, manifest.json and available ctest.xml and gui-receipt.txt. On PASS all four are required. The ZIP comment (Nanshe-B03-evidence-v1) covers all members. The inner Nanshe-B03-Windows-v1 manifest covers the other three, driver and runtime pins, binary hashes, commands, results, desktop counts and verified instance digest. The full GUI event and exit logs are in gate.txt. No automatic upload. Digests verify content integrity without authenticating the sender.

Developer regression uses b03_tests.py through the existing launcher test runner. On POSIX it interprets the two batch files and substitutes the Windows boundaries only in a temporary copy. This cannot establish native execution.

## Local resource report

Rebuild the reference adapter and endpoint together. Probe [resource supervision v1](Service-v1.md#resource-supervision-v1) separately. For a model, set `Options::supervised` and `Options::report` to true. Set `policy.context`, `policy.rssMiB` and, with an explicit GPU request, `policy.vramMiB` locally. Omit unsupported settings only when they are optional for the caller.

The child creates a bounded, private `.resources` file exclusively in the fresh per-launch store. No extra handle is inherited. After confirmed process exit the controller validates the file handle, reads at most 2048 bytes and marks it for deletion. Read `resourceReport()` from Child or VcccPort on the controller worker after retirement or a confirmed startup rejection. Empty means unavailable. Treat the bytes as untrusted JSON and check the v1 shape before display. Reject ambiguous values. Keep reports separate from Ack, Final, committed snapshots and the journal. A missing report does not change the verified turn outcome.

## Shared reservations and evidence

The Windows controller may set `policy.poolMiB`, `policy.poolVramMiB` and `policy.leaseMs`. Defaults enable [shared accounting](Service-v1.md#aggregate-reservations) without adding a cap or changing the B09 wire format. Keep local process quarantine and the independent history pin. Expiry cannot prove that a worker has exited. The per-user registry contains numeric reservations only.

The [native evidence workflow](../../scripts/windows/README.md#native-evidence) exercises the CPU bridge and local Windows witnesses independently of VCCC. It cannot approve 0x30 or supersede B02. Existing B03 qualification remains explicitly selected.

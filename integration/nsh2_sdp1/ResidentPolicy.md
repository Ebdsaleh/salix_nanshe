# Resident lifecycle and client contract • B01

## Local operator settings

Use either existing interactive operator. Enter `/idle` for readback, `/idle off` to disable inactivity retirement, `/idle on 120` to enable a two-minute interval, or `/idle on` to reuse the stored interval. `/status` includes the preference. Changes are local to the current OS user, across conversations. The value persists independently of workspace, role and online settings.

From integration/nsh2_sdp1 the equivalent offline commands are:

```sh
python -I -B resident_idle.py status
python -I -B resident_idle.py off
python -I -B resident_idle.py on 60
```

For VCCC settings, use a trusted local selector and fixed arguments to this helper, never a model-generated command. The compiled endpoint also provides `nanshe-packet --describe-idle` without starting inference. Both return JSON such as:

```json
{"contract":"nanshe.idle/1","enabled":true,"seconds":60,"source":"saved"}
```

A missing file returns source default. Invalid data uses source invalid and the historical enabled 60-second policy. Only decimal integers 1 through 600 without padding are accepted. The helper atomically replaces a small local record after flush and fsync and verifies readback. Its path is %LOCALAPPDATA%/SalixNanshe/resident.idle on Windows and $HOME/.config/SalixNanshe/resident.idle on Linux. These trusted local profile roots must be consistent between operator and child. Do not place settings in an untrusted repository. The record contains exactly `nanshe.idle/1 E S` followed by LF, with E equal to 0 or 1 and S the interval.

The endpoint samples the preference on entry to idle and about every 250 ms while idle. A change applies to elapsed idle time since load or settlement, so shortening the interval may cause immediate yield. Active inference and receipt settlement are outside that timer. Reading status does not restart it. Disabled means no retirement due solely to inactivity. The independent 600-second supervision ceiling checked between turns, 16 channels, waiting controller yield, lease validation, RAM and device pressure, explicit shutdown, peer loss, Stop and active deadlines remain in force. This is no guarantee of permanent residency. The bridge retains a 610-second watchdog. A yielded session needs explicit recovery using the last committed pin.

## Origin and client behaviour

The authenticated connection and launch key own the turn. NSH2/SDP1, typed Final, Ack and experimental negotiation are unchanged. The private resident-client/1 JSON bridge adds origin (launch conversation key) on events and idle on status and ready. Retain the epoch, originating conversation, request, ticket and correlation until settlement. Reject stale sessions. Send the existing exact receipt fields only. Do not echo origin as an additional receipt field. Send the receipt from the staging consumer even when the view is hidden. Failure to stage within the existing deadline cannot become a commit. Preview text is provisional.

Viewing another tab is local UI state. Do not issue Stop, Q, disconnect, a new launch or a replacement session on selection. Keep processing the original channel independently and journal only to its pinned conversation. A genuinely different submitted conversation needs its own authenticated history binding. The existing connection cannot be retargeted. Keep explicit cancellation tied to the active ticket.

At VCCC dev f04a64d8a75e56ad1b3deaedf63120b17dc2fc35 src/windows_resident_port.hpp has a separate 55-second reuse cutoff, a 540-second lifetime margin, session-change checks and a 60-second idle label. VCCC owns adopting this preference for reuse and display, retaining lifetime, identity and actual yield checks. A view switch must not cause a new request or an eligibility check that retires an active worker. Core cannot prevent a client from explicitly closing its transport. Test nonblocking navigation on the GUI separately.

## Evidence routes

The default Windows evidence profile retains 15 tests. Its resident fixture runs idle transition, retirement, recovery and hidden-origin delivery tests inside a temporary local profile. The Linux resident suite uses the same witness. Synthetic replies establish transport and history mechanics only.

For a future scheduled Windows window, the optional `nanshe.bat evidence resident` profile runs the standard gate followed by the existing resident_pair.py witness in an isolated Release SM75 CUDA build. It requires the approved local Qwen4 GGUF, CUDA 12.x and one RTX 2080 SUPER. There is no download, branch update or C0/C1/C2 rerun. The native bundle records the checked-out source, resource and device evidence, binary/model hashes, two-turn output and exact-marker observation. Review the generated function manually without executing it. This route does not test GUI navigation or activate VCCC's own observer. The profile is not a request for native execution.

# Resident lifecycle and client contract • B01

## Local operator settings

Fresh profiles keep healthy idle models loaded. Automatic idle unloading is OFF. Enabling it without a duration selects 3600 seconds (60 minutes). The machine-readable contract is [ResidentIdle.json](ResidentIdle.json). Existing NSH2 control records do not change.

| Operator | Helper arguments | Effect |
|---|---|---|
| `/idle` | `status` or no arguments | Read the effective preference without writing |
| `/idle on` | `on` | Enable for 3600 seconds, including after a previously shorter setting |
| `/idle on 120` | `on 120` | Explicit two-minute interval |
| `/idle off` | `off` | Disable and retain the displayed interval |
| `/idle off 7200` | `off 7200` | Save disabled with a two-hour interval |

Use either resident operator. The status command includes the idle object. A UI that wants to restore a particular saved interval must send the numeric argument explicitly. Values are canonical decimal integers 1 through 86400 inclusive (one day). Reject signs, leading zeroes, fractions, whitespace within an argument, extra arguments and out-of-range values. Never clamp. The one-day upper bound applies only to the optional interval.

From the product root, use a trusted Python interpreter with isolated mode. These helper invocations neither launch a model nor make a network request.

```sh
python -I -B integration/nsh2_sdp1/resident_idle.py status
python -I -B integration/nsh2_sdp1/resident_idle.py on
python -I -B integration/nsh2_sdp1/resident_idle.py off
```

The helper and `nanshe-packet --describe-idle` return one JSON object. Exit 0 indicates readback. A refused helper write exits 1. If publication or verification fails, refresh before reporting state. Fields are a literal contract string, JSON Boolean, integer seconds and a source string.

```json
{"contract":"nanshe.idle/2","enabled":false,"seconds":3600,"source":"default"}
```

- `default` means no record. The previous implicit enabled 60-second default was never written by the Core reader. Missing records therefore migrate to OFF without any disk write.
- `legacy` preserves a valid v1 file, including explicit ON at 60 seconds. A hand-created file cannot be distinguished from an explicit save, so a valid record always wins. The old 1–600 range remains strict when parsing v1. No automatic rewriting on status, refresh, launch or restart.
- `saved` is v2. An explicit save writes exactly `nanshe.idle/2 E S` followed by one LF in ASCII, E equal to 0 or 1 and S the decimal interval. The helper flushes, fsyncs, atomically replaces the file and checks readback.
- `invalid` exposes an unusable record. Display a warning. The effective preference is OFF and 3600 seconds. Do not destroy or rewrite invalid bytes on read.

Storage is %LOCALAPPDATA%/SalixNanshe/resident.idle on Windows and $HOME/.config/SalixNanshe/resident.idle on Linux. Use consistent trusted local profile roots for helper and endpoint. Do not mix v1 binaries with v2 writes. An old endpoint may treat v2 as invalid and apply its historical enabled 60-second fallback.

## Supervision and diagnostics

The former 600000 ms test measured time since session entry even across active turns. The two Python controllers separately retired idle connections at 610 seconds. Neither age test applies to a loaded resident now. The empty catalog bridge still closes after 610 seconds following failed model transition, with no model attached. No keepalive messages or synthetic activity are needed.

The idle timer runs only while awaiting another turn. It starts at readiness or the last settlement. Active inference and receipt settlement are outside it. The endpoint reloads local preferences on entry and approximately every 250 ms while waiting. Shortening the interval may cause immediate yield. Reading status does not restart the interval. Peer checks, lease expiry and renewal, queued-controller yield, host and device pressure, cancellation, explicit shutdown, the 16-channel capacity, authenticated history and bounded operation deadlines still apply. A disabled preference cannot override them.

The endpoint emits retirement diagnostics on stderr where captured. Reasons include `idle_timeout`, `controller_shutdown` (Q), `governor` with the resource limit, `queue`, `lease_invalid` and `channel_limit`. A Y alone does not carry a reason. A client without local telemetry must report generic yield, distinguish explicit Stop and retain uncertain or failed transport results. Do not infer timeout from age.

## Origin and client behaviour

The authenticated connection and launch key own the turn. NSH2/SDP1, typed Final, Ack and experimental negotiation are unchanged. The private resident-client/1 JSON bridge adds origin (launch conversation key) on events and idle on status and ready. Retain the epoch, originating conversation, request, ticket and correlation until settlement. Reject stale sessions. Send the existing exact receipt fields only. Do not echo origin as an additional receipt field. Send the receipt from the staging consumer even when the view is hidden. Failure to stage within the existing deadline cannot become a commit. Preview text is provisional.

Viewing another tab is local UI state. Do not issue Stop, Q, disconnect, a new launch or a replacement session on selection. Keep processing the original channel independently and journal only to its pinned conversation. A genuinely different submitted conversation needs its own authenticated history binding. The existing connection cannot be retargeted. Keep explicit cancellation tied to the active ticket.

### VCCC follow-on

At VCCC dev 2aade288dc28f87bfe4ed4bf62183dd24288b919:

1. Pin the matching updated endpoint and helper together. Refresh the helper hash and product source pins. Validate contract v2, source and field types before applying any preference. Use explicit arguments without a shell.
2. Replace the old range and initial checkbox values. A first opt-in uses 60 minutes. Preserve explicit legacy seconds exactly. Refresh after Save and after restarting the UI. Do not turn a displayed default into a persisted setting on startup.
3. In src/windows_resident_port.hpp remove the independent 600000 ms reuse veto and lifetime-window label. Consume Y and real process state. Keep session, profile, model identity, journal pin, settlement and turn-capacity checks. Never ping to keep a resident loaded. Do not respawn on a timer.
4. Qualify navigation and same-load use beyond ten minutes with no activity, explicit short expiry, readiness after Stop, and automatic Send-triggered startup separately on Windows.

## Evidence routes

For the long offline Linux or Windows check, build the normal CPU integration targets and run `python -B integration/nsh2_sdp1/resident_idle_soak.py PATH_TO_ENDPOINT` from the product root. Use an otherwise empty reservation pool. This intentionally sleeps 615 seconds between two committed turns. Run separately from CTest because other resident tests exercise mandatory queue yield.

The default Windows evidence profile retains 15 tests. Its resident fixture runs idle transition, retirement, recovery and hidden-origin delivery tests inside a temporary local profile. The Linux resident suite uses the same witness. Synthetic replies establish transport and history mechanics only.

For a future scheduled Windows window, the optional `nanshe.bat evidence resident` profile runs the standard gate followed by the existing resident_pair.py witness in an isolated Release SM75 CUDA build. It requires the approved local Qwen4 GGUF, CUDA 12.x and one RTX 2080 SUPER. There is no download, branch update or C0/C1/C2 rerun. The native bundle records the checked-out source, resource and device evidence, binary/model hashes, two-turn output and exact-marker observation. Review the generated function manually without executing it. This route does not test GUI navigation or activate VCCC's own observer. The profile is not a request for native execution.

# P5092 Bluetooth handoff client

`bluetooth_handoff_helper` is a separate ARM/QNX client of the stock
BluetoothSmartphoneIntegration COMM service. It does not start `dio_manager`.
This is an experimental native ABI adapter; Agent startup, client connection and Carplay mode dispatch were observed on the HU; restoration still requires validation.

The receiver starts it on an authenticated `disableBluetooth` command carrying
a colon-separated MAC in `params.deviceID`, before network `app.ready`. The
helper initializes OSAL/Util/COMM Agent, registers the typed reply service,
connects the generated stock proxy and calls mode 2 (Carplay). Native libraries,
proxy library and the complete project framework configuration are fingerprinted
before initialization. A different firmware/configuration fails closed.

The reply interface has six message callback slots and two client lifecycle slots. Replies log Bluetooth state and flags;
the meanings of the non-mode callbacks are deliberately left unassigned.
A zero immediate method result means dispatch, not completed profile disconnect,
RF shutdown or audio readiness. The Bluetooth state reply is likewise not evidence that
all profiles are disconnected.

An open stdin pipe owns the experiment. EOF or SIGTERM releases it: the helper
sends mode 0 (Nothing), waits briefly for a new BT_ACTIVE state publication, disconnects and
unregisters. The receiver allows one child and does not reuse it for another
session. A delayed connection checks stdin before dispatch. Abnormal termination
uses the stock last-client disconnect restoration path; this also requires HU
validation. The parent bounds teardown and reaps the child.

The SI manager owns its diagnostic file on stderr; its inherited stdout may be
`/dev/null`. The handoff spawner maps both child output descriptors to that
owned stderr so the helper's stdout async logger reaches the manager capture.
The host regression starts a real child with parent stdout discarded and checks
that helper diagnostics and the parent's exit result both survive in the log.
In the 2026-10-30 capture `readback-collect.72b90684ea4e6519`, the phone requested
handoff after RECORD and both video SETUPs, but only `child_started` was saved.
The helper remained running at collection. At RECORD +16.7 seconds the phone
tore down type 110 only; control feedback and type 111 continued through the end
of the capture. Neither completed BT disconnect nor its causal relationship to
main-screen teardown can be established from that capture. The user confirmed
switching the MMI screen before video stopped, consistent with the preceding HMI
changeModes request and selective screen teardown rather than a session loss.

Wireless sessions run without `dio_manager`; the helper relies on this launch-mode
invariant and does not query the process table. It takes an exclusive
`/tmp/wcp-bt-handoff.lock` to prevent two experiment clients. A crashed or
initialization-failed helper retains the lock, so the normal reboot clearing
`/tmp` is needed before another experiment.

`tests/bluetooth_handoff_initialization_test.c` checks initialization diagnostics
and framework filename validation with host mocks. The retired process-table
gate and its capture evidence are recorded in
`p5092-bt-handoff-process-query.md`.

`deploy/wireless/handoff/framework.json` is a full project copy of the stock
framework configuration with a dynamic-id `wireless_handoff` agent and a reply
worker priority. The stock file itself is not kept in the repository; its size,
CRC-32 and checksums are pinned in `scripts/stock_framework.py`. The helper selects that
copy through its own `IPL_CONFIG_FILE_FRAMEWORK`. P5092 selects the override's
format by filename; an extensionless path is ignored. The helper requires a
`.json` suffix before loading native libraries. The firmware framework file
and startup scripts are unchanged. The hook copies the reviewed project bytes
in full into a read-only `/tmp/wcp-bt-framework-PID.json` file; it never edits fields
on the HU. Binaries/configuration are recreated in full after reboot.
The captured Agent abort and filename-selection evidence are recorded in
`p5092-bt-handoff-config-filename.md`.

Build just this component with `sh scripts/build_bluetooth_handoff_helper.sh`.
Build a combined experiment with:

```sh
WIRELESS_MAIN_ONLY=1 WIRELESS_BT_HANDOFF=1 \
    sh scripts/build_wireless_bundle.sh
```

The handoff option defaults to 0. When enabled, both the helper and complete
configuration are embedded in `build/wireless-receiver/libbt_wireless.so`; the
bundle manifest records their hashes. Runtime files are project-owned `/tmp`
files, and no runtime firmware remount is required.

Validation: ARM/QNX compilation and layout assertions, saved ARM serialization
and UUID vectors, and sanitizer receiver integration with a mock child. The
latter tests commands before type130, malformed/missing addresses, duplicate
control/event commands, session EOF restoration, and private-address redaction.
It does not execute native COMM transport or Bluetooth on a HU.

Expected logs: `initializing stage=...`, `connecting app_ready_gate=0`,
`dispatch mode=2 result=0`, `bluetooth_handoff_reply=bt_state state=3 name=BT_NOT_ACTIVE`, and at teardown
`dispatch mode=0`, `restore dispatch_result=0 bt_active_observed=...`, `child_exit code=...`.
Correlate those with `type130_connected`, network Identification/MFi, and
`audio_setup_accepted type=100/101`. Audio still goes to the diagnostic discard
sink; this change does not connect the QNX PCM adapter.

Initialization diagnostics revision 1 records the verified framework path,
size, CRC and override match, then begin/end records for `osal_constructor`,
`util`, `agent` and `agent_start`. Begin records contain monotonic milliseconds;
end records contain elapsed milliseconds and `errno_after` (time is -1 when
unavailable). The last begin without an end identifies a call that did not
return before termination. `agent_start_result` preserves the raw native return
value; `agent_ready` records the separate callback-based readiness result. `errno_after` is only
an observation of native calls, not a documented COMM error code or proof of
failure. It is reset before each measured call so an earlier phase cannot
contaminate the next phase's diagnostic. Records omit configuration contents
and the phone address. Host mocks verify phase records, errno isolation and
both zero and nonzero native results; native COMM operation still requires a
user-provided HU capture.

Helper diagnostics use `cp_log_printf`/`cp_log_puts` through the shared
`async_log` queue, including initialization records and early failures. The
process starts the writer before native initialization. Every terminal path
after logger startup uses `finish_process`: drain the logger, then `_exit`.
A blocked sink can lose the diagnostic tail.

Initialization diagnostics revision 2 installs a main-thread native
`ipl::CustomErrorStorage` before OSAL/Util initialization. Phase checkpoints use
`isError(false)` and `get()` without acknowledging/clearing errors. The native
action callback also records chains when the framework reports an unhandled
error. Each record retains a bounded chain index, numeric ID, source basename
and line. Only the exact known binary-stream-end reason receives a symbolic
classification; other reasons are `unclassified`. Arbitrary native reason text,
callback context text and phone addresses are not copied to these records.
A checkpoint stage names the observation point; retained errors can include
acknowledged residue from an earlier phase. Native worker threads do not share
this thread-local storage. Errors that the
framework acknowledges entirely within a call can still escape checkpoints.

A static `AgentStarterEventReceiver` supplies both destructor slots and the
third `receive` slot. `start_event` records raw Event/Detail values; the saved
`AgentStartStatus::receive` implementation establishes event 0 as started and
1 as failed. Detail meanings remain unassigned. The pointer remains valid for
late callbacks through process exit. Passing a receiver may change native
failure reporting/retry scheduling compared with NULL. The helper calls start once
and waits for the asynchronous readiness callback; it does not retry initialization.

`agent_snapshot` after construction and start retains raw agent/broker IDs,
transport configuration/setup bytes, start latch and dynamic-ID flag. These
are observations of pinned native state, not proof of a completed Bluetooth
handoff, and are not an atomic snapshot of native workers. No configuration,
startup bool or Bluetooth method argument is changed.

SIGALRM is blocked before creating the logger and native workers. A dedicated
`sigwait` thread records the deadline and drains the logger before exit 124;
it does not destroy main-thread ErrorStorage from the wrong thread. Native
objects, including ErrorStorage, remain allocated until process termination.
There is no `atexit` cleanup or native static destruction while COMM workers
remain live. This also covers missing symbols, initialization failures and
normal teardown after mode 0/disconnect/unregister have been requested.
The initialization-failure lock is retained as before. See the
brokerproxy exit fix.

Host sanitizer tests cover callback dispatch, literal ARM field layouts,
bounded/cyclic error chains, private-text omission, errno preservation,
non-acknowledging checkpoints and deadline drain. The saved-firmware inspector
pins layouts and callback slots; Unicorn executes the real native start-failure
callback boundary. These checks do not execute a live COMM broker. See
`p5092-bt-handoff-initialization-diagnostics.md`.

After a false return with dynamic ID and configured transport, the helper waits
for `started` for at most three seconds. Readiness also requires a nonzero,
non-provisional Agent ID, configured transport, no failed/unknown event and an
open parent session. The native latch remains untouched. A failed event is sticky
and cancels the session even if a later started event arrives. Missing JSON errors
expose only the sanitized filename basename. See
asynchronous startup fix.

The reply implementation includes six message slots and two client lifecycle
slots (6 connected, 7 disconnected). See the reply lifecycle ABI fix.

The reply state enum is separate from the command mode enum. Restoration requires
a fresh `BT_ACTIVE` (1) event after the pre-dispatch snapshot and a successful
mode 0 dispatch; stale ACTIVE, UNKNOWN (0), inactive, unavailable and unrecognized
states do not qualify. A timeout is reported as unconfirmed, then disconnect and
unregister still run. This is an unsolicited state observation, not a correlated
command acknowledgement or proof of profile reconnection. User Bluetooth settings
are not overridden. See restore state fix.

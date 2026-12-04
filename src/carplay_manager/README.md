# carplay_manager

SI-managed CarPlay process for the native wireless SI package. It owns one
native Agent shared by smartphone-app and DSICarplay and runs the network
receiver in this process. SI owns launch/stop; BT supplies the authenticated
bootstrap. Stock firmware configuration and boot scripts remain unchanged.

`wlan/` owns the WLAN receiver, discovery, pairing, network control and
media orchestration. Both transports share [the DSICarplay provider](dsicarplay/README.md)
and [cover art](coverart/README.md). `unified_runtime.c` selects the transport
and starts the receiver after native setup. The subsystem exposes
`wlan_receiver_run`; it has no executable `main` or embedding flag.
Transport-independent AirPlay code lives in `airplay/` and is used by
both `usb/airplay/` and `wlan/`. Neither transport implements or owns the
other transport's protocol library.

Platform contracts live under `profile/`: `cp_audio_focus` in `audio_focus.h`
shares role/stream preparation, polling and capture gating; `cp_hmi_platform`
in `hmi_platform.h` shares request dequeue, input ownership, modes and text input.
Both transports implement them with one native session, `native_session.*`
(`cm_native_session`): DSI port, HMI platform, audio focus, readiness
publication with modes/text-input replay and the start lifecycle. `usb/runtime.c`
and `wlan/receiver.c` own one each; `unified_runtime.c` lends the shared
provider to the WLAN host. The
research CLI creates its own adapter and wraps it in the same managed host.
SETUP decoding is shared through `airplay/setup.*`: borrowed typed descriptors,
one role-name classifier and explicit PCM-role mapping. USB owns its admission
table in `usb/airplay/session.c`; WLAN uses `wlan/setup_policy.*`. Both adapters
consume the same parsed fields while retaining batch/ID/codec/port policy.
`session/audio.*` owns the common helper/lane contract (one preparation order,
deadlines and retirement for both transports); policies supply configuration/
keys, statistics validation and diagnostics. `session/video.*` owns CVR2
open/rollback, the shared asynchronous owner-close pool and command-demand
arbitration.
Keys/address/port and identity-retention policy remain in the adapters; see
[session ownership](session/README.md). `session/event.*`, `command.*` and
`feedback.*` own command framing/CSeq and delivery/reply state, incoming command
validation/dispatch and feedback serialization. Adapters retain channel framing,
authentication, native completion and correlation/admission policy.
`session/streams.*` and `lifetime.*` own the single stream SETUP contract
(request order, accepted subset, reply snapshot), selective/full TEARDOWN and
RECORD queued/delivered milestones for both transports (user-approved alignment
of USB to WLAN, 2026-11-08). Channel/listener negotiation stays in each
transport. Outbound HMI commands on both transports complete on full write and
replies are matched by explicit CSeq only; see the
divergence map.
The user-approved 2026-11-07 session alignment gives USB the existing WLAN
compatibility acknowledgements for malformed/unhandled POST commands and
unperformed BT handoff, while retaining explicit text-input errors and native
argument validation. Both transports apply the speech capture gate after helper
STARTED, so initial capture can precede PAUSE; helper admission is unchanged.

The USB path attempts an **authenticated USB iAP2 control session**; complete
wired CarPlay media remains unfinished. Detection,
SYN/ACK, accepted Identify, MFi certificate/signature exchange and phone AA05
must complete before the parent reports SETUP_COMPLETED. The worker then stays
alive until teardown, client loss or transport failure. The parent manager now
opens the initial wired AirPlay listener after this milestone through
`usb/runtime.*`, alongside the shared HMI provider. The child owns only
USB/iAP2/MFi; network teardown completes before child cancellation. DSICarplay now
shares the manager Agent; wired media integration remains incomplete. USB STARTED
is never fabricated.
The 2026-10-14 user capture confirmed USB Identify/MFi; the new network stage
remains unvalidated on the HU.

## Components and contract

- `smartphone_native.c`: P5092 ARM32 Agent `dio_manager`, stock framework,
  typed smartphone-app service instance 2 and six RPC callbacks with the
  generated caller Proxy argument. Retains native device SharedPtr and peer
  Proxy copies. Watchdog preserves the signed cookie; flush has no dirty
  persistence to drain. Terminal state replies run on the provider AO and
  reject obsolete client/session epochs. Client loss stops the manager.
- `carplay_manager.c`: process entry, logger, signal handling and worker entry dispatch.
- `iap2/iap2_application_router.*`: shared iAP2 application dispatch for USB
  (`usb/iap2_application.c`) and WLAN (`wlan/iap2_tunnel_session.c`). It owns
  decoded Now Playing/phone state, routes route guidance and once-only stub
  classification, and returns a status; each transport keeps its own
  authentication gate, vehicle and HID handling, logs and failure policy.
- `usb/supervisor.c`: owns attempts, worker generation and shutdown. At most
  three bootstrap attempts, 75 seconds each, with 250 ms retry delay. The
  deadline includes live identity and both MFi operations; it stops applying
  after authenticated readiness. Runtime failure emits STOPPED/ERROR and exits
  for SI supervision. The parent starts its worker in a private process group,
  cancels its helpers together with it, escalates TERM to KILL after 500 ms and
  reaps its direct child before retry. No stock firmware process is stopped.
- `usb/worker.c`: separate executable mode of the same binary. Drops inherited
  firmware descriptors, opens `/dev/otg-cinemo` with O_RDWR, handles short
  reads/writes and reports fixed-size progress records over a private pipe.
  Blocking driver I/O cannot hang the parent's COMM AO; attempt deadlines
  belong to the parent. The existing MFi helper runs asynchronously via shared
  mfi_auth_job; no certificate or signature operation blocks the COMM AO.
  TERM tries cooperative helper cancellation/reaping; KILL is the fallback.
- `usb/iap2_link.*`: uses common iAP2 framing/checksum validation with an explicit
  USB profile. Handles control reply fragmentation, submitted-frame ACK
  tracking and bounded retransmission using peer limits, plus negotiated
  ackless mode. Detection and peer SYN alone are insufficient: peer ACK and
  output submission precede readiness. Invalid or premature auth success fails.
- `usb/identity_child.c` and `usb/iap2_identity.*`: launch the independent identity
  provider with preload removed and config source selection preserved, validate
  its exclusive mode-0600 result, merge a minimal USB capability profile and
  remove the boot-local identity file. Identity strings/serial/certificate bytes
  are never logged. Cancellation also covers this helper and temporary output.

Profile advertises control v2, one-packet window and a 4096-byte frame capacity,
with ACK/retransmission parameters. These are bounded diagnostic choices,
not recovered stock defaults. Marker/SYN retries are bounded by the parent
attempt deadline. EA/file-transfer sessions are not advertised or accepted.
The explicit USB flag permits control v2 and peer ackless negotiation while
keeping network-only file/message behavior disabled. Existing BT profiles stay
unchanged. The current stock MFi backend supports exactly 20-byte challenges;
other lengths fail instead of being silently truncated or reinterpreted.

USB Identify uses the live identity-only helper result; no saved identity is
embedded or used as fallback. Application message lists remain empty until
handlers migrate. USB Host tag is 0x0010, transport ID 1, iAP2/CarPlay children
present; power fields match the saved stock values 02/0000. Child 3 is retained
as literal 01: reference calls it an interface number, but the stock builder
produces it from a boolean, so its P5092 semantics remain unconfirmed.
The common C/Python Serial/USB Device/USB Host tag names were corrected to
0x000e/0x000f/0x0010; the existing wireless profile bytes are unchanged.

Only NEW connector is accepted initially. OLD requires the additional stock
PPS role-swap path; setup explicitly fails until that operation is implemented
and checked. Missing/unknown context is also rejected. Scalar connector is
read from a retained native SDeviceInfo; its shared string is not interpreted
as an endpoint pathname.

The SI child creates/appends the owned mode-0600 regular file
`/tmp/carplay-manager.log` before native initialization and records PID, argc
and argv0. It rejects symlinks/foreign owner or mode/inode mismatches. The log
occupies stderr fd 2 so USB workers and firmware helpers inherit the same sink;
standalone worker tests continue to use their caller's stderr. TERM/INT handlers
are reinstalled after OSAL/COMM initialization before the supervisor runs.
This preserves cooperative shutdown when native startup resets dispositions.
Startup fixture tests close stderr and model that reset; real HU acceptance of
this correction remains pending.
The scoped QNX boot-file metadata profile accepts the reported link count2
seen in saved /tmp PID/lock captures, while host builds retain count1/hard-link
rejection. Effective owner, mode/type and dev/inode checks remain active.
The same profile covers the identity helper's boot-local output. See the
offline startup analysis
for the evidence, reproduction and limits.

The native adapter fingerprints stock framework and its dependencies before
loading them. The published Agent owns `/dev/eso/dio_manager`; an existing
owner causes initialization to fail. It shares the current wireless native
provider's owner lock and must not coexist with that Agent or stock DIO.
The framework is neither replaced
nor extended. The process must be executed by absolute pathname and with no
public CLI arguments, matching a direct SI child launch; the existing DIO hook
wrapper is not a launch profile for this target.

## Verification and artifacts

`sh scripts/test_carplay_manager.sh` compiles the portable link tests with
ASan/UBSan and runs the actual USB worker against a raw host PTY. Tests cover
fragmented/coalesced handshake, checksums, SYN without ACK, BT v2 rejection,
supervisor retry limits, cancellation/reaping and refusal to convert a link
milestone into SETUP_COMPLETED. Full synthetic session tests execute real
worker/helper processes with synthetic identity/certificate/signature data:
multi-frame certificate, lost ACK/retransmission, accepted/rejected Identify,
forged AA05, unsupported challenge, helper failure, helper cancellation and
ackless peers. They do not execute the stock firmware identity/MFi ABI.
The native callbacks are not replaced with a
fake success provider in the normal host executable: Agent startup fails there.
The lifecycle test explicitly substitutes reply recording and a synthetic child.

`scripts/build_carplay_manager.sh` is a development target producing
`build/carplay-manager/carplay_manager`, `identity_provider`, `mfi_auth_helper`
and a hash manifest with the QNX ARM compiler. All three are runtime dependencies
of session mode, including after a reboot. This development output is not
a complete installation bundle. A user request for a project build still
requires the repository's full rebuild/package workflow, including the
native-SI bundle; this isolated compiler check does not fulfill that request.
The development target also compiles a bundle-only `file_verifier` from the
existing SI launcher; it is used exclusively in checksum mode for manual
capture/installation and never replaces SI.

The local [review profile](../../deploy/carplay_manager/README.md) now retains
the complete captured SI configuration and its complete proposed replacement
under deploy. Only the child executable and cleanupScript change. The captured
original already selects the project supervisor; it is not a factory baseline.
`scripts/package_carplay_manager.py` validates the configuration delta,
development source provenance and executable hashes/ARM headers before creating
`build/p5092-carplay-manager-review/`. It refuses to overwrite an existing review
directory. This output remains review-only. The separate whole-file installer
and packager require full current helper originals/absence markers, stock SI/BT
and the unchanged framework capture. The user-only capture bundle retains these
inputs for local validation before packaging installation/recovery. See the
manual workflow.
No HU connection has been performed by the agent.

## Next stage

Confirm actual phone acceptance of minimal USB Identify/MFi and native
callback/registration lifetime with SI; extend OLD role preparation and validate
QNX process-group/helper ownership and driver pending-I/O cleanup on unplug.
USB bootstrap was captured successfully on 2026-10-14. The QNX development
manager now starts the scoped carplay0 IPv6 listener and retained SAP et=16.
Wired Bonjour and live /info now advertise the user-requested stock feature mask
`0x144440b80`, and Bonjour includes `flags=0x4`. This declaration change does not
add rotation, redundant/encrypted audio or other backend behavior. The profile retains the
validated HMI main display, cluster display/viewAreas, knob HID and screen-only initial modes. The parent
retains HMI configuration before discovery/control dispatch. RECORD/event/video
lifecycle and wired PCM output SETUP/focus/helper/driver startup are implemented;
PCM microphone and Siri/phone roles are implemented; USB Now Playing, cover art
and phone/power application updates share wireless codecs and the
[common iAP2 scheduler](iap2/README.md). Both transports use the same application
priorities, ACK completion boundary and complete Stop batch. Native media buttons
use AirPlay Eso_Playback on both transports; neither declares iAP2 HID. The common application profile
declares stock Library/RGI/EA messages with explicit placeholders. VehicleStatus,
GPGGA/GPRMC and PASCD use the manager-owned native provider and session scheduler
for USB and wireless; see vehicle data. Listener/SETUP/info response completion never implies STARTED.
Phone discovery/acceptance remains unvalidated. See
wired playback.

References: provider ABI,
lifecycle,
DiPlay/xcertplay comparison.

QNX USB workers use native `spawn()` with an explicit four-entry descriptor map:
closed stdin/stdout, logger stderr, and status pipe fd3. A new process group
retains supervisor cancellation of the worker and its helpers. Host builds use
`posix_spawn`; host lifecycle tests also exercise the native map contract through
a real-process adapter. The next hardware gate is resolving the captured EBADF
from the previous posix_spawn path.

Identity helpers also use an explicit native QNX map (closed stdin/stdout and
logger stderr), preserving the worker group and filtered config environment.
The full synthetic session suite exercises native maps for identity and MFi,
including identity cancellation/failure and status-fd isolation. See the
endpoint/helper offline verification.

Endpoint-loss tests cover missing open, disconnect before detection, disconnect
during an MFi job and after session readiness, including helper reaping and
stage-specific logs. An integrated host fixture executes the actual supervisor
and workers: rejected Identify retries with fresh authentication on the same PTY,
and post-ready endpoint loss produces STOPPED/ERROR without another bootstrap.
This does not establish QNX pending-I/O cleanup or hardware reopen behavior.

A USB attempt retains one SYN payload: identical retransmissions are accepted,
changed timers/session descriptors fail with CHANGED_SYN and require a fresh
attempt. This is a conservative adapter policy; live renegotiation compatibility
is unverified. Session tests cover MFi-before-Identify without premature readiness
and exact auth-packet duplicates without repeated helper execution, including
ackless mode. The supervisor fixture also retries a changed-SYN failure.

Final-ACK tests withhold Identify/signature acknowledgements, accept valid
piggyback ACKs, and exercise the last fragment of a large signature. Retry
exhaustion logs `transport_failure=retry_exhausted` and the actual retry count.
The integrated supervisor retries a signature-ACK timeout with fresh authentication;
post-ready AA05 is idempotent and AuthenticationFailed terminates the worker.

Readiness is revoked before current-epoch failure/cancellation cleanup. Native
AO delivery rechecks readiness for queued SETUP_COMPLETED, so same-epoch USB
loss cannot leave a late ready reply eligible. Terminal replies remain eligible
without readiness. `scripts/test_carplay_manager_native_events.sh` executes the
actual QNX-compiled delivery/watchdog callbacks in local ARM with mutex/libc
mocks; it does not execute COMM scheduling or connect to the HU.

Native teardown/client-loss callbacks revoke valid/ready/setup state immediately
under the manager mutex. Late setup cannot arm a cancelled context; only fresh
init permits setup again. Context references remain retained until normal cleanup.
The ARM callback oracle covers ten lifecycle snapshots with explicit native
copy/destroy mocks, alongside reply delivery and watchdog tests.
# Explicit transport descriptor

`cm_bind_session` accepts a validated scalar descriptor before native init/setup,
matching this process PID and refusing replacement while a context is active.
Native init checks the physical connector against the bound descriptor. WLAN
cannot enter the current USB supervisor: until its worker/core binding is
connected, setup fails before any USB helper launches. Legacy development
launch remains explicitly USB-only. The descriptor codec is shared with SI;
its presence is not an IPC authentication/authorization proof.

## Shared native Agent attachment

`cm_native_attach` adds only the smartphone-app service to an already started
process-local Agent owned by the provider coordinator. It fingerprints unchanged
stock configuration/libraries, but does not acquire another owner lock, change
the framework environment, initialize OSAL/Util again, construct/start an Agent,
or destroy the borrowed Agent. Manager initialization is serialized by its mutex.

The owner calls `cm_native_withdraw` before its Agent shutdown, then
`cm_native_detach` after shutdown has joined callbacks. Pending state events
retain the native dependencies and the owner must retain its Agent/provider/lock.
Standalone `cm_native_start/stop` still owns its own Agent. Production main/BT
transport ownership has not yet switched to the new shared path.

`scripts/test_carplay_manager_shared_agent.sh` executes the compiled ARM attach,
withdraw and detach path, including the actual CRC loops over six saved files.
Native factory/registration/OS and owner shutdown are explicit mocks. A second
Agent bootstrap/lock/environment operation aborts that oracle; pending events
refuse disposal and the borrowed Agent bytes remain untouched. This is offline
ownership evidence, not native COMM scheduling or on-unit validation.

`shared_services.c/.h` is the consumer bridge: DSI starts the one Agent and
attaches smartphone-app through its extension callbacks. Startup waits for that
registration with a bounded deadline; stop withdraws services and waits for the
coordinator's closure result before freeing either context. A failed start may
return an owned context through the output pointer if cleanup retained native
dependencies. Existing native ownership refuses a second provider startup.

The bridge sanitizer test covers synchronous/asynchronous startup, provider and
partial attach failure, retained detach and preservation of an existing owner.
`check_carplay_manager_shared_qnx.sh` links both native providers and the bridge
in an isolated QNX/O2 verification module with undefined-symbol checking. The
module excludes both transport runtimes.

## Unified process runtime

`unified_runtime.c` selects and owns the transport runtime. It creates the
wired runtime for USB or runs the WLAN receiver in-process. It closes the
transport before releasing the shared services and their Agent.
The manager always enters `cm_unified_run` and links the actual
wireless subsystem in [`wlan/`](wlan/README.md). It always runs inside
this process; no embedding flag or receiver `main` selects another production
mode. `wlan/sources.list` lists the receiver and supporting components.
`shared_sources.list` lists the common manager implementation used by both
transports. The shared provider has its own `dsicarplay/sources.list`.
Research-only executable and host fixture adapters live in `tools/` and `tests/`.
Default SI USB argv remains valid and now uses the shared Agent. Managed mode is
`--si-session SOCKET`. WLAN requires the authenticated CSW1 bootstrap offer on
that channel and passes a typed configuration to the receiver.
This is the internal launch contract, not a manual installation instruction.

Managed mode authenticates the actual parent, binds the SI descriptor before
registration, and echoes accepted parameters before publishing native services. Its USB
supervisor checks the owner channel; WLAN waits for native setup and runs the
core synchronously in this process with the same provider. Listener readiness
reports SETUP_COMPLETED; delivered encrypted RECORD with event/control validation
reports STARTED. Core return closes media/helpers/resources before reporting
native teardown completion. Bootstrap authorization requires the live BT owner
and its exact token until the protected managed Wi-Fi session reports STARTED.
After that, SI/manager own that existing network session independently of BT.
SI/BT must supply the actual bootstrap owner in the launch;
the channel's SI credentials do not authenticate a separately claimed BT PID.

`test_carplay_manager_unified.sh` exercises the actual runtime and parent/child
channel with native-service/core boundary mocks for default USB, managed USB and
WLAN. `check_carplay_manager_unified_qnx.sh` links the actual complete executable,
not a deployment bundle. Full installation packaging/BT ownership and parent
SI descriptor admission are still pending. Existing real receiver loopback tests
pass separately; the managed direct-event path still requires integrated and HU
validation.

The CSW1 session-channel entry supplies WLAN bootstrap through the authenticated
SI parent connection, using only `--si-session SOCKET` in argv. It includes the
BT owner PID/credentials/birth and immutable CBT1 data bound to the descriptor's
epoch/generation. The manager validates kernel PID/UID/GID/birth before registering
services, builds the receiver configuration from that snapshot and derives helper
paths from the validated PID and the descriptor's
BT connection generation. All boot-local helper/configuration/ready/gate paths
use the BT producer's `PID-generation` suffix. An SI launch retry on the same BT
connection retains these paths; a later BT connection selects new paths.
The 2026-10-30 forced-BT capture (`readback-collect.cd8dcb1fd287ae2a`) confirmed
successful SDP/RFCOMM/MFi/Identify followed by two immediate receiver exits with
status 2: the manager still derived PID-only paths while BT created generation
paths. The unified runtime test checks all nine paths, including the reviewed
handoff JSON suffix, across connection generations and checks typed configuration
delivery at the receiver boundary. The manager periodically
revalidates owner identity until Wi-Fi STARTED; earlier loss is terminal for this
launch and cannot be reversed by a late STARTED. The full offer is
ACKed after parameter validation and before shared service registration. WLAN
requires CSW1. CSM1 remains available for USB session descriptors.

SI actor/transport and native WLAN discovery/selection are connected for accepted
BT sources. Every CBT1 version 2 offer is SI-owned; the flags that once
selected shadow, main-only, probe or no-handoff modes are removed. `test_carplay_manager_unified.sh` exercises the
actual runtime/channel with real host process birth/credentials and an explicit
credential/loss fixture; native services and receiver loop remain mocked. It is
not HU or end-to-end wireless validation.

The actual receiver core supplies a synchronous bound-listener/public-key
callback before LISTENING. The manager sends endpoint status through CSW1, using
the descriptor's PID/launch/generation; it refuses native setup completion
without that callback in verified mode. SI withholds the endpoint until native
setup completion and withdraws it on stop. No readiness file grants authority.

## Wireless source ownership (2026-10-27)

The receiver sources and their source list now live under `wlan/`.
Production builds link them directly into `carplay_manager`, without a receiver
embedding switch. The optional research adapter at
`tools/wireless/receiver_main.c` owns its own executable entry point and runs
one managed session per process; host tests share `tests/wireless_receiver_harness.h`.
Build scripts, source manifests, consumers and tests follow the new paths.

Local verification: the full ten-stage native-SI rebuild and final sixteen-artifact
package/provenance checks pass. The manager/channel sanitizer test, real managed
receiver loopback test, 44 deployment/recovery tests, QNX compile/link checks and
scoped formatter checks pass. Comparing all 52 moved C/header files confirms
that only include paths, formatting and removal of receiver `main` changed.
The runtime shutdown/setup problem in capture `15e95143e8b36f4b` is not fixed by
this source ownership refactor; hardware validation remains pending.
The complete host receiver suite also passes, including the separate research
adapter, fixed ports, encrypted main/cluster video, mixed streams, automatic
video recovery and receive/readiness checks.

## Native startup diagnostics (2026-10-27)

The `init` and `setup` handlers log `carplay_manager=callback name=... stage=enter`
before dereferencing the native self/context and `stage=leave` on return, with
PID and monotonic milliseconds. Setup return also records validation, queued
setup and stop/cancel flags captured under the manager mutex. These markers do
not grant readiness or change native callback admission.

`setup_wait` marks waiting for SI setup. `owner_lost` identifies signal, provider
or SI channel loss once; existing bootstrap-loss messages remain separate.
`runtime_end` records entry into normal service cleanup; `process_end` records
normal return after cleanup and before draining the logger. SIGINT/SIGTERM handlers
only retain the signal number; they perform no logging. No crash handler is added.
A fatal exit may leave only an entry marker and the SI-side native exit record.

The SI log records native `init`/`setup` submission/return, timer delivery and
explicit native stop requests with launch identity. Its process-exit diagnostic
now includes actual exited PID, exit code versus signal and monotonic time. See
ExitState evidence and limits.

## One application runtime (2026-10-27)

The application entry always calls `cm_unified_run`. USB/WLAN remains a runtime
descriptor decision; worker/helper commands retain their early entry dispatch.
The separate legacy USB application startup branch is removed, including its
conditional argument handling and QNX exit selection. QNX exit always drains
the logger and uses the existing `_exit` rule after shared service cleanup.

Host startup, lifecycle and USB restart fixtures link the actual runtime and
replace only shared firmware services through `carplay_manager_service_fixture.h`.
The fixture retains partial-start cleanup and refuses accidental WLAN entry.
Worker executables use a service boundary that cannot start firmware on host.
The existing USB/WLAN channel integration fixture still tests both transports.
SIGTERM in application fixtures is checked as cooperative owner loss (status 1),
including the diagnostic cause and worker reaping; worker-only cancellation
retains its own status contract. Positive fcntl results, QNX log metadata, closed
stdio and native signal disposition reset remain covered.

Verification: QNX-preprocessed application code matches the previous production
configuration with whitespace ignored. Full ten-stage rebuild and final
sixteen-artifact package verification pass. Startup/lifecycle/worker suites,
USB restart continuation, USB/WLAN runtime/channel checks, wired USB/helper
checks and 44 deployment/recovery tests pass. The prior manager diagnostics
remain included; this refactor has no new HU validation.

## COMM startup contract (2026-10-27)

Managed startup accepts and validates the immutable descriptor/bootstrap, sends
its exact ACK, then publishes native services. SI uses current COMM proxy-ready
as the only init/setup trigger. Channel parameter-acceptance notifications are
telemetry, not a second startup condition. Native setup queued during service
publication remains pending until the shared runtime is ready to consume it.
The native service/context/owner checks, loss handling and receiver readiness
contract remain intact. See stock evidence and regression scope.

Startup exits in `unified_runtime.c` now emit `startup_failed` with stage/reason
and an operation-specific errno (zero for logical rejections). Parent channel
creation and exchanges report their own exact failure boundary. Cleanup records
services completion/retention and channel-close errno. The host runtime fixture
checks actual emitted failure stages and verifies bootstrap tokens stay out of
diagnostics. See the COMM startup contract document for fields and scope.

Agent ownership uses the QNX name `wcp-dsicarplay-provider`, shared by the native
DSICarplay coordinator and standalone smartphone provider. QNX releases this
ownership on process death; stale `/tmp` lock files do not block a replacement.
An existing firmware Agent endpoint still prevents takeover. Early coordinator
failure wakes shared service startup immediately. Native registration logs expose
the raw registration result and current native alive state; SI proxy readiness
remains a separate COMM notification.


Wi-Fi ownership transfer uses the existing WR_SESSION_STARTED -> native STARTED
path. The embedded core proves encrypted control/event transport, pair verification,
SETUP and actual RECORD response delivery within the startup budget before this
callback. WLAN STARTED is now published through the native smartphone service;
the separate wired readiness guard remains. After transfer, the manager retains
SI/channel, provider, epoch and stop checks, while the receiver authorizes only
its current protected control connection rather than a BT PID or gate file.
A phone whole TEARDOWN reports WR_SESSION_ENDED; the manager then publishes
STOPPED + TEARDOWN_COMPLETE, as for USB, instead of STOPPED + ERROR.
The transfer cannot authorize another connection after control loss.

The parent `usb/iap2_application.*` owns the authenticated USB application epoch, while
`usb/iap2_link.*` retains physical framing/ACK/retry ownership in the worker.
Both transports use the manager-owned [artwork component](coverart/README.md).
The Phone and Now Playing modules in `iap2/` decode and apply updates for both
transports. Each adapter checks session readiness and publishes the updated
state through its own DSI integration.

USB application contract and validation
cover Now Playing subscriptions, physical-link media completion and artwork.

Startup normally appends to `/tmp/carplay-manager.log`. If its checked reopen
fails, the manager exclusively creates `/tmp/carplay-manager.log.PID`, logs the
primary operation/errno and available metadata, and continues through the same
async logger. Both paths retain regular-file, effective-owner, permissions and
QNX link-profile checks; the primary reopen also checks device/inode identity.
Failure of both paths exits with status 70 before worker startup. Collection
includes PID logs in `capture.carplay-manager-fallback.log`. See the
USB replug investigation
for the latest capture and remaining manual validation.

The embedded wireless core claims the process-lifetime QNX name
`wcp-wireless-receiver` before accessing pairing state. SIGKILL releases this
name in the kernel. Receiver startup/cleanup no longer creates or removes
`/tmp/wcp-receiver.lock` on HU; old markers cannot block a later SI launch.
Host fixtures use a checked, stable-inode kernel record lock instead.

## VC telephone tab

[Telephony](telephony/README.md) now owns recents/favorites and call-control
encoders for both transports. Phone/power updates and route guidance share one
CPHB connection owned by the [cluster coordinator](cluster/README.md). Java adapts the upstream gated PHONE BAP bridge; the
DIO hook is removed from sources/build and retired by the installer.

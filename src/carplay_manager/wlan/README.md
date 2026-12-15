# carplay_manager wireless subsystem

Type103 now carries buffered AAC-LC 48-kHz stereo over TCP/APAP in the existing
supervised audio service. Negotiated `mainBuffered` metadata, cookies, NTP anchors,
rate/flush controls and WAI v12 ACKs are described in the
implementation and validation report.
The earlier diagnostic/declaration bring-up below is retained as history.

Wired and wireless now share pending rotary accumulation
in the existing DSI queue. Matching consecutive deltas use one argument field;
button/direction/client/focus boundaries and in-flight reports remain separate.

Application Identification now shares the common USB/wireless registry:
17 sent / 16 received application IDs, plus five wireless additions in each
direction (21/21 total; ae03 excluded for power capability NONE). The four real subscriptions retain their shared codec;
remaining common receive messages have explicit bounded-log placeholders.

The network side of CarPlay runs inside `carplay_manager`. SI launches the manager,
which lends its DSI provider to `wlan_receiver_run` after native setup.
Bluetooth supplies authorization and Wi-Fi details; the manager reports listener
readiness through its SI session channel. There is no separate receiver process
in the installed native-SI profile.

`sources.list` lists this subsystem and its supporting components. The separate
`src/carplay_manager/airplay/sources.list` owns the transport-independent AirPlay library;
the manager and research builds also link `../dsicarplay/sources.list`.
`receiver.c` has no `main` or build-time embedding mode.
The optional research executable owns a separate adapter at
[`tools/wireless/receiver_main.c`](../../../tools/wireless/receiver_main.c);
local protocol fixtures live under `tests/`.

## Platform port

The managed host lends the `dsicarplay_provider` until receiver cleanup returns.
The receiver drives it through its `cm_native_session` (`../native_session.h`),
shared with USB: HMI platform, audio focus, readiness publication and the start
lifecycle; other DSI calls (vehicle lease, iAP2 publication, cover art) go to
the provider directly. Every receiver run is managed: the host supplies the
session, its generation and the provider. The host CLI
(`tools/wireless/receiver_cli.h`) starts its own provider and builds the same
managed host. A NULL provider preserves the provider-absent research path: no
commands/data, no provider failure, wake FD -1.

USB and WLAN share `profile/audio_focus.h` (`cp_audio_focus`) and
`profile/hmi_platform.h` (`cp_hmi_platform`). PCM roles keep their existing
meanings: media uses media focus; speech uses microphone focus; announcement
and telephony use main-output focus. Prepared/poll/cancel for those main-output
roles still use the microphone transaction. USB keeps readiness/modes capture
gates and releases media by stream ID. WLAN retains its direct capture gate,
cancels pending media focus on failures, and omits cancellation on focus loss
or successful stream teardown as before. Call order and diagnostic strings
remain unchanged.

WLAN-specific HMI completion retains original client/RPC, native error, CSeq
and detail, with per-event batching in `hmi_bridge.c`. USB completion uses its
transport result enum and request object; these semantics stay separate.
WLAN also exposes readiness/session publication, wait observations and
configuration generations. Lifecycle attempt/abort/failure/drain/wakeup,
vehicle snapshot/warning leases, phone epochs and text input go through the
same port. Existing `iap2_app_sinks` dispatch Now Playing and phone updates
through it after the unchanged authentication/session guards. Coverart receives
only the port's opaque borrowed backend pointer for the existing shared worker.

Offline validation covers both adapters, the managed receiver (embedded and CLI),
custom callbacks, provider-absent operation and QNX compilation. Manual HU
validation remains required for startup/reconnect, HMI command completion,
media/announcement/telephony focus, microphone pause/resume, Now Playing,
phone/vehicle publication, artwork and teardown. No HU connection or deployment
is performed by this refactoring.

## Shared SETUP parsing

`airplay/setup.*` parses stream metadata once into typed descriptors used by the
audio, video and type130 handlers. `setup_policy.*` supplies this transport's
fixed type/role tables. Accepted-subset semantics, input order, existing scalar
coercions, codec/direction limits, crypto identity reservation and exact failure
statuses remain WLAN policy. The unsupported buffered-audio path retains its
existing rejection diagnostic. Role names and explicit PCM-role mapping are
shared with USB; the diagnostic legacy speech selector is not reinterpreted.

`media.c` supplies fixed policy callbacks to `session/audio.*`, which owns the
common helper receive/tick loop and lane state. WLAN retains codec/key/port
preparation, repeated native prepared/poll ordering, retired-generation close
acknowledgements, independent lane cancellation, deadlines and diagnostics.
Speech capture gating follows STARTED; the helper protocol is unchanged.

`session/video.*` owns CVR2 open/admission, wiping and detached owner-close jobs.
WLAN supplies the ChaCha/IPv4 request, logs and nonblocking close preparation;
its fixed policy clears the port while retaining the last stream identity.
The shared drain runs with the existing per-tick budget/deadline. Old jobs never
mutate a replacement lane, and detached encrypted command ownership is retained.

`session/command.*` supplies command/type dispatch, text-input validation and
modes parsing. WLAN retains auth/method admission, diagnostics, session-before-
modes publication and BT action admission. `session/event.*` owns framing,
CSeq, transaction state and write/reply milestones. The channel still encrypts
header/body appends separately and retains ciphertext until physical write.
Native/iAP/video completion order and ambiguous unnumbered reply handling stay
fixed WLAN policy. `session/feedback.*` serializes entries selected by WLAN's
input/high-audio identity and clock rules.

`session/streams.*` owns batch application, readiness/rollback and selective
TEARDOWN. WLAN's fixed callbacks retain input-order accepted subsets, scalar/
identity policy and the SETUP reply snapshot taken before helper readiness.
`session/lifetime.*` owns RECORD acceptance/delivery and whole-close/drain
phases. WLAN still queues the TEARDOWN reply before native withdrawal, then
waits for response/application-stop writes or the existing deadline. Channel/
listener SETUP, auth, timing and SI/BT/iAP transport policy remain here.

`ports.h` defines the WLAN ports used by the receiver and the host PF generator.
`lifetime.h` owns receiver lifetime policy. The manager's `wlan_bootstrap`
uses that policy to build the typed receiver configuration after validating the
BT owner. The receiver reports to the manager only through the callbacks in
`receiver.h`; the CSI1 lease client (`si_lease.*`) was removed on 2026-11-09.

The receiver handles Bonjour, HTTP/plist requests, pair-setup and pair-verify,
encrypted control/event traffic and the type-130 iAP2 tunnel. Network iAP2
certificate/signature requests use [mfi_auth_helper](../../mfi_auth_helper/README.md);
AirPlay `/auth-setup` uses [mfi_sap_helper](../../mfi_sap_helper/README.md).
The helpers call the stock MFi library in separate child processes.

`receiver.c` owns the session, authorization, request dispatch, mixed-stream
SETUP orchestration and event loop. `media.c` implements receiver-local
audio SETUP, session audio-service supervision and legacy feedback, plus video SETUP delegation,
service IPC events and media command/response correlation. Its API is declared in
`media.h`. Shared [`airplay/clock.*`](../airplay/README.md)
owns monotonic/NTP clocks and the timing wire format. `timing.*` owns
IPv4 UDP request/response handling, peer port and polling deadlines. Audio
feedback uses the shared clock. HTTP/RTSP, plist, control records, stream IDs and
pairing also belong to the shared AirPlay library.
Shared private session state and orchestration services live in
`receiver_internal.h`. Stream ID reservation stays with the session owner
and remains common to audio, video and type130. Other files in this directory
implement HTTP, encrypted records, plist, discovery and port handling.
`handle` dispatches requests to separate peer-response,
pair-setup, pair-verify, command, auth-setup, feedback, RECORD and TEARDOWN handlers.
`handle_command` owns `/command` authorization, bounded `modesChanged` resource
ownership diagnostics (without a HU context switch), POST dispatch (including Bluetooth
handoff) and the response for both control and event channels.
`handle_setup` validates authentication/plist framing, then delegates to session
or stream setup. `setup_streams` walks the list once and passes the current
plist entry to `wireless_audio_setup`, `wireless_video_setup` or `setup_data`. Each handler
validates and opens only that stream; accepted results form one response in
input order, following the pinned xcertplay `AirPlaySession.handleStreams`.
A rejected stream does not cancel successful streams or prevent processing
later entries. A request containing accepted audio defers its entire reply
until service readiness, plus HMI readiness for media; a readiness failure rolls back every lane staged
by that request. Other SETUPs are refused while this bounded operation is pending. If none succeeds, the receiver returns an explicit HTTP/RTSP
error (unlike xcertplay's empty successful list). One lane of each supported
type is available; audio100/101, screen110/111 and data130 may share a SETUP.
A failed handler cleans up its own resources. IDs used during allocation remain
reserved until session cleanup, preventing nonce-counter restart with a reused key.
The channel/authorization gates and request dispatch order remain in `handle`.
Shared protocol and media code lives in [common](../../common/README.md).
Every diagnostic build accepts output LPCM audio 100/101 into a discard sink.
Every build includes type110/111 video SETUP delegation to
`carplay_video_service`; it does not establish that
complete wireless CarPlay or stock media integration works on the HU.

## Firmware Bonjour backend

`mdns.c` uses the shared [`common/dnssd`](../dnssd/README.md)
platform runtime to load P5092 `libdns_sd.so.1` and handle daemon DNS-SD IPC; the receiver no longer sends or decodes multicast DNS packets. It checks
that its bind IPv4 belongs to `uap0`, uses that interface index for both the host
A record and `_airplay._tcp` service, and preserves the existing instance, TXT
identity/capabilities and actual listener port. Registration callbacks run in the
receiver's `select` loop. The service is submitted after the A record succeeds.

Before writing readiness, the receiver connects to an available `mdnsd` or starts
`/mnt/app/armle/usr/sbin/mdnsd -f` as its own child. `/var/run/mdnsd` must
already exist as a real directory; common code applies the stock writable mode
without creating it. Failure aborts bootstrap. QNX uses a native three-fd spawn
map and shutdown signals only its unreaped child. It neither invokes the stock shell preparation script
nor modifies firmware files. DNS-SD descriptors are closed on helper exec.

The Bluetooth authorization gate controls publication and withdrawal, including
the separate A record. Daemon/registration failures withdraw both refs and retry
with a two-second delay without closing control/media sessions. Receiver shutdown
stops only its own daemon child, never an adopted daemon. SIGKILL of the receiver
cannot run this cleanup; a surviving daemon can be adopted on the next start.

Discovery mechanisms are shared with the unified wired adapter; IPv4/uap0,
authorization, TXT capabilities, retries and CarPlayControl stay wireless-owned.
External stock processes can still kill or restart a borrowed daemon. On-unit discovery, privilege and
runtime-directory behavior remain to be validated manually. See
firmware research.

Host builds use an isolated DNS-SD ABI fixture, never the macOS Bonjour daemon.
`sh scripts/test_wireless_mdns.sh` covers gate transitions, exact TXT values,
interface/address registration, callback failures, IPC loss, retry, process
ownership and directory failures. A successful registration callback establishes
daemon acceptance, not receipt by a phone.

## CarPlay Control discovery/connect

`wireless_carplay_control.*` discovers the phone's `_carplay-ctrl._tcp` through
stock DNS-SD on `uap0` and sends a nonblocking `/ctrl-int/1/connect` request.
It matches TXT `id` to the Bluetooth-authenticated phone identifier from
`0x4e0e` field0, delivered by the hook in a private token-bound `<gate>.phone`
file. Missing/mismatching target identity never selects an arbitrary phone.
IPv4 endpoints use the bound AP subnet; IPv6 supports link-local addresses with
an explicit interface scope. HTTP uses the HU's device ID and source version.

Authorization, successful local AirPlay publication and an idle control/session
owner gate this path. Incoming control connections/SETUP cancel it, including
an incoming listener event in the same `select` iteration. Operations expire
within5s; failed HTTP attempts are limited to3 with3s backoff. HTTP200 prevents
another request in that epoch, and does not establish session readiness.
Daemon loss restores discovery; gate revocation and service removal cancel refs
and sockets. Full reconnect policy after a finished session remains separate.

`sh scripts/test_wireless_carplay_control.sh` tests synthetic DNS-SD callbacks
and real loopback HTTP. See CarPlay Control implementation/evidence
for target IPC, limits, verification and manual HU checks.

## Build and verify

Run `bash scripts/build_wireless_receiver.sh` from the repository root to build
`build/wireless-receiver/wireless_receiver`, `mfi_sap_helper` and
`wireless_net_observer` with Docker/QNX. This step alone does not prepare all
runtime identity/configuration files or the Bluetooth handoff library; use
`scripts/build_wireless_bundle.sh` for the combined experimental bundle.

Host builds use `scripts/build_wireless_receiver_host.sh`. The suite includes
`scripts/test_wireless_teardown.sh` (actual C dispatch/atomic selectors, retained
ID/key epoch, late event reply ownership, response-before-EOF and cleanup), plus
independent encrypted pairing tests with six successive sessions on one process
and real video-service selective owner/decoder shutdown. Run the host suite:

```sh
PAIR_TEST_PYTHON=/path/to/python-with-cryptography bash scripts/test_wireless_receiver.sh
```

The default host executable uses `tests/wireless_receiver_harness.c`: only the
firmware COMM initialization/configuration boundary is replaced by the real
portable DSI model. The CLI runs one managed session per process and logs
`receiver_host event=listening|started|ended` plus `receiver_host listening
port=N` from the `listening` callback; the Python test writes the HMI
configuration and the authorization gate before launch, reads the port from that
line (CLI arguments: `... TOKEN GATE SECONDS diagnostic ...`), then waits for
`wireless_startup stage=handshake_permitted`. The production receiver still
performs configuration generation checks, the internal service gate and
encrypted phone traffic. The startup unit test separately checks missing/stale
configuration. The harness is never compiled into
the QNX receiver. Authorization revocation closes the native session; restoring
the token does not revive its old sockets. Event tests exercise application
socket-write completion, write timeouts, partial writes, ignored late responses and CSeq exhaustion.

It exercises synthetic phone sessions over loopback, including MFi child
responses. This is distinct from real phone acceptance and on-unit validation.

`/info` is built directly by `src/carplay_manager/profile/info.c` into a bounded in-memory binary
plist at startup. No `info.bin` is read, embedded, reconstructed or installed.
The CLI's third positional argument is now the MAC-format `DEVICE_ID`, followed
by the existing bind/token/ready/gate arguments; `--bluetooth-id=MAC` follows
`--video` and precedes handoff arguments. The combined hook passes both saved
endpoint identities explicitly. Without that option, Bluetooth identity defaults
to device identity. The pairing UUID remains a separate persistent identity. The manager loads
`/mnt/persist/wcp-receiver.identity`, creating a random UUID v4 and Ed25519 seed
only when both that file and `/mnt/persist/wcp-receiver.peer` are absent. Existing
WCPID1 bytes and paired phones survive upgrades. Neither the build nor the BT
hook supplies these keys; the deployment bundle has no `identity.bin`. Storage
or entropy failure stops startup with errno. An invalid identity, or a peer file
without its identity, is refused without rekeying. First creation uses exclusive
0600 creation, sync and readback before any endpoint publication. A crash during
that first write may leave an invalid file, which requires explicit manual
recovery; startup never replaces it automatically.
The cluster is omitted for `--video=main`; diagnostic `none` keeps the full profile.
Stable P5092 display/HID/modes declarations and OEM artwork are reviewed source
resources, with cluster calibration shared with `carplay_geometry.h`.
`info-profile.json` is a host-only export of this exact C builder for bundle checks
and review; the head-unit receiver never opens it. Saved endpoint-check responses
may still be captured as `info.bin`, which is diagnostic output, not runtime input.
See profile and xcertplay comparison.

Before readiness, `/info` transport `macAddress` is refreshed from the interface
owning the bind IPv4 address. Failure emits `info_mac_failure` before
`stop=info_transport_mac_unresolved`; collection includes both in `SUMMARY.txt`.
The diagnostic records `stage` (`info`, `getifaddrs`, `select`, `patch`), a specific
`reason`, bind IP, interface name, IPv4/AF_LINK counts, matching records, link
length fields and plist MAC length. `errno` is captured immediately on
`getifaddrs` failure; validation failures report zero rather than stale libc
errno. Raw MAC values and `/info` contents are not printed. Diagnostics do not
bypass readiness validation or substitute a saved address.
Repeated valid AF_LINK records for the bound interface are accepted when their
MAC bytes agree. Different MACs still fail with `reason=link_ambiguous`; malformed
records remain failures. Successful refresh logs `info_mac_selection` with
interface and record counts, also included in the session-bound SUMMARY.

If Bluetooth is accepted but the receiver sees no phone connection, the user
can run `python3 scripts/check_wireless_endpoint.py --session /path/to/session`
from the Mac on the MMI hotspot. First collect a current capture with receiver
readiness and no control client. The check requires phase `installed` and runs
once per session: 12 seconds of passive mDNS on the Mac's AP route, then one
RTSP GET `/info` on the dedicated control port. It checks PTR/SRV/TXT/A endpoint
fields and the returned device ID/source version. It does not verify the mDNS
public key, pairing, phone acceptance or media. Raw data and results stay under
`<session>/mac-endpoint-check.*`; the terminal prints only check booleans/path.
The request consumes one of the receiver's bounded control-client slots and
will appear as a Mac connection in the next capture; do not count it as iPhone
progress. Do not run after the receiver has accepted a real client or ended.
No firmware upload is needed for this Mac helper. The agent uses offline
fixtures only and never runs it against the HU.

`iap2_tunnel_session.*` owns the network iAP2 adapter, send completion,
deadlines and adapter errors. It uses the shared protocol core in `../common/iap2/`.

Types110/111 delegate setup to the already-running
`carplay_video_service` via owner IPC. It passes the negotiated shared secret,
streamConnectionID and IPv4 bind/peer; the service opens TCP42104/42105, receives,
authenticates and forwards frames to its own renderer child. This process no
longer accepts any video TCP or launches video decoders; its build no longer
links the screen receive/parser/supervisor library. After `SAP_HELPER`, pass
`--video=main|cluster|both|none`, followed by mandatory `IAP_IDENTITY IAP_HELPER`.
Startup requires absolute iAP paths and an executable helper, but does not require
the identity file to exist yet: BT publishes it after listener-ready and BT
identification/authentication. Data SETUP must read and validate the complete
identity before initializing network iAP2; a missing or malformed file is refused.
The receiver supports only the full network iAP2 application mode; missing
identity/helper arguments are rejected before startup.
Omitting the option disables video. Decoder paths are no longer accepted as
enable switches.
Type110 requires a service built with `CARPLAY_VIDEO_MAIN=1` and its packaged
`wireless_video_decoder`. Main output always uses graphical ID59 presentation; USB110
remains stock. `scripts/build_wireless_bundle.sh ...`
embeds only receiver/MFi/network helpers and launches `--video=both`.
Install the enabled automatic service bundle separately. Bundle preflight checks
its executable files and enable marker; SETUP verifies runtime IPC availability.
Wireless installation replaces the four complete PF boot profiles from
`deploy/wireless/firewall/`; it does not require an earlier matching PF installation
or matching active RAM copy. Their single reviewed `.original` copies in that
directory are used for recovery; installed originals are not downloaded or saved
per session. Stage and installed checks verify only uploaded bytes. Reboot loads
these rules. Bluetooth restore leaves standard PF rules installed. The automatic
bundle also installs these profiles, with its own original backup/restore path.
Legacy sessions marked `firewall_required` remain unsupported.
The automatic service bundle must be installed and enabled. Before launching
the receiver, the Bluetooth hook invokes the service command `carplay_video_service
--wait-ready /mnt/app/root/hooks --main`. It only waits for
cluster, main and splash IPC endpoints without launching a monitor or service; failure aborts bootstrap before endpoint publication.
The receiver remains an IPC client; missing/busy service during SETUP returns 503.
Service IDR/view events share the encrypted event channel with iAP and HID.
`event.h` allocates one increasing CSeq for iAP, HID, media, changeModes, requestUI and requestSiri;
With the Wi-Fi iAP2 application profile, producers serialize socket writes,
not peer responses. A command completes only after its entire encrypted request
has reached the socket. Absolute byte boundaries survive partial writes and
queue compaction. All event HTTP/RTSP responses are logged and ignored, including
late errors and responses without CSeq; they cannot complete a newer command.
Input IPC ACK and mode/UI completion mean local socket delivery, not phone acceptance.
changeModes/requestUI/requestSiri use a 3000 ms write deadline; actual ownership is updated
only by incoming modesChanged. The former link-only response-based mode/UI
completion was removed (2026-11-08): the iAP2 helper is mandatory, so it was
unreachable at runtime. Media IDR
and view commands likewise release ownership on full write. Socket failures and
write deadlines still fail the session; negotiated iAP2 link ACK remains separate.
The iAP send count is separate from CSeq.
There is no 100000-send cap or per-command CSeq range. The local numbering policy
uses nonzero 32-bit values without reuse; exhaustion closes the current session
and the next event connection starts at one. This is not a claimed wire limit.
Socket-write completion matches local xcertplay
AirPlaySession.sendCommandLocked/runEventRead behavior.
The matching Java patch selects splash/video context using local P/V status;
stock SI connected state remains separate. The legacy Java main-menu model/context fallback has been removed;
cluster/voice functions remain. Visible output needs HU validation.

Media commands (`forceKeyFrame`/`updateViewArea`) have a two-second socket-write
deadline. Expiry closes the session; a missing or late peer response after full
socket delivery does not stall it. EOF, unrecoverable IPC errors, ENDED/FAILED
and SETUP rollback retain per-lane cleanup. Command construction/queue errors
are fatal: the caller cleans up before any partial RTSP record can be sent.

Media next/previous use the AirPlay Eso_Playback `hidSendReport` on the event
channel, exactly as USB does (2026-11-08; the former iAP2 Media Playback Remote
HID is removed). A media report is an ordinary event command: it completes on
full write, after which a press holds 50 ms. Repeated presses and unpaired
releases have no report edge; audio-focus or client loss sends the release.
While a command awaits socket delivery, new HID/iAP/media commands wait.
The adapter keeps bounded deferred work: the latest desired view and one IDR
flag. Sending consumes only that action, preserving service events received
during a partial write. Full delivery releases ownership; peer replies are
ignored. A write failure or timeout requires session teardown. Missing a necessary
IDR can independently trigger the screen/decoder watchdog; framing,
authentication, nonce and watchdog checks remain unchanged.

Cluster cleanup drops deferred IDR/view commands but retains an already queued
or sent media transaction as the sole event owner, with its deadline disabled.
Selective/full TEARDOWN and session cleanup retain their existing behavior.
A phone-issued SETUP with a fresh ID can reopen either lane; old IDs stay forbidden
until the verified key epoch ends. Late/duplicate explicit replies
are ignored by the shared event dispatcher and cannot complete or reject a
different transaction.
The host suite exercises this with controlled monotonic times including
unflushed request timeouts and ignored late replies. These are host checks, not HU validation.

Receiver video SETUP support is always built in.
`CARPLAY_VIDEO_MAIN=0|1` controls the service type110 lane, and
`CARPLAY_DECODER_PROFILE=cluster|main-display|cluster-diagnostic` selects
the standalone decoder profile. Defaults are 0 and cluster respectively.
The obsolete `WIRELESS_VIDEO` setting is rejected with migration guidance.
## Diagnostic audio 100/101

No audio enable flag is required. Each lane owns its data/control UDP sockets,
key, source-port pin, bounded queue and counters. Implemented receive formats are
16-bit 16 kHz mono (`0x10`) and 16-bit 48 kHz stereo (`0x8000`). `audioType`
is metadata, not direction or a QNX route. A nonzero phone `dataPort` requests
input in the pinned reference and is rejected on both types. AAC, Opus, input
and unknown formats/categories are rejected explicitly.

The experimental `/info` retains all nine existing output rows and now follows
DiPlay `292b2dd` at 48 kHz with microphone declarations: type 100 compatibility
input is PCM mono `0x4154`; default, telephony and speechRecognition input is
PCM mono + Opus `0x70004154`. Type102 remains main high audio/AAC over UDP.
A tenth type103/media output row declares AAC-LC `0x800000` for TCP Enhanced
buffering; `mainBufferedInfo` is an empty dictionary. Session SETUP enables
`mainBuffered` only when offered in the phone's features array. The same rule
applies to `videoPlayback` (CarPlay video): echoed only when offered, with
the live `videoPlaybackInfo.videoPlaybackAllowed` value in `/info`. Permission
requires valid Park plus an acknowledged player scope; changes are published as
`setVideoPlaybackAllowed` on the encrypted event channel after negotiation.
Its type-130
control sessions belong to the shared session engine and never enter
`setup_data` or `close_data`, which keep owning the iAP2 tunnel (see
[`../session/README.md`](../session/README.md)).

**These are declarations only; microphone and Enhanced buffering are not
implemented.** That declaration experiment added no capture, uplink or type103
TCP receiver. The current type 102/media implementation is described below and
in the audio service README. Existing output masks and nine latency rows are unchanged; zero
latencies are reference values, not measured HU delays. Unsupported SETUP
selections return 461, including unsupported type 102 roles/formats and all
type103 requests; supported type 102/media returns 503 if preparation/readiness fails. Parsed audio metadata
(type, recognized role, format and ports) is logged before resource/session
refusal, without keys or audio contents. Unsupported buffered control methods
are logged and refused on the control channel.
See the complete manual experiment and recovery plan.
Acceptance means observing iPhone route changes and new requests, not audible sound.
Look for `audio_setup`, `audio_setup_field audioFormat=...`,
`audio_setup_rejected` and `setup_stream_rejected` in the collected receiver log.

Each audio SETUP handler validates one stream, allocates its data/control
listeners and returns their real ports plus `streamConnectionID`. Mixed lists
return all accepted streams; duplicate lanes and reused seeds are refused.
Active-lane replacement returns 455. Selective TEARDOWN supports audio 100/101
and screen 110/111, including mixed requests. It validates the entire nonempty
`streams` array before closing any lane (up to the local eight-selector bound).
Malformed selectors/IDs return 400; unsupported types return 461. A missing ID
selects the current lane. An explicit `streamConnectionID` must match that lane's
last successfully established identity, including after close; an ID for a never
established lane or an older identity after replacement returns 400. Repeated
selectors and already closed lanes are idempotent; each owner is closed once.
Re-create with a fresh connection ID. Closing a screen shuts down only its
service owner through the existing bounded CVR2 EOF/drain contract; the service
cancels its network/decoder lifecycle. Other screen/audio lanes, verified control,
session SETUP/RECORD, timing, iAP2 and authorization remain intact.

Full TEARDOWN (absent body or a valid dictionary without `streams`) queues 200,
stops accepting further session requests/work, drains the control response, then
closes the current connection and runs full session cleanup. Receiver process,
main control listener, readiness, authorization gate and stored pairing survive.
`clients` is a diagnostic count, not a cumulative four-connection admission limit.
A new incoming connection must pass authorization and fresh pair-verify/SETUP.
This enables a new connection; it is **not automatic reconnect**, and does not
reset the outgoing bootstrap acceptance latch or resend `/connect`.
Full-response drain has a local 2000 ms bound. A stalled/broken peer can prevent
delivery; timeout/socket failure logs unconfirmed delivery and releases the
session, retaining the listener. This bound is separate from media/iAP2/
establishment timeouts and does not extend bounded probe lifetime.
Socket failure, signal or the existing bounded probe deadline can preempt response
delivery; local send completion cannot prove remote receipt after TCP failure.

Established control/event silence is observed without closing the session. Once
both sockets have had no successful read for 5000 ms, `transport_idle` logs each
channel's byte counters, read age and partial plaintext/encrypted/output queues,
at most once per 5000 ms. Any successful read (including a partial request) clears
the observation and logs `read_resumed`. These are socket observations, not Wi-Fi
link status or evidence that the phone received outgoing commands. Static video
and paused audio remain valid; the establishment timeout still stops at SETUP.

Cluster close retains any pending media event transaction (zero deadline,
detached owner); main close retains pending HID correlation and the existing
button-release path. Late replies without CSeq drain the old sole transaction
before a new producer can send. Without its reply, event producers may remain
blocked until full session cleanup; no blind pending reset or resend is added.
IDs remain reserved across audio/video/type130 until control-session cleanup.
Control loss clears keys/PCM; a new verified session has a fresh ID epoch.
Socket/sink/stale errors close only the affected audio lane; control response
failure closes the full session. An epoch allows at most 32 reserved IDs.

Data is authenticated and queued by private `audio_session` inside
`carplay_audio_service`, with bounded work per lane. `audio_sink=discard` counts delivered
PCM and discards it without capture. Success means receive readiness, not
playback. Control UDP is drained with peer-IP filtering like the independent
reference; no audio-control RTCP response or retransmit is implemented.
The separate session timing port supplies the clock used by `/feedback`.

`POST /feedback` on verified, authorized control returns an empty 200 when no
output audio lane is active. Otherwise its binary plist contains `streams`,
with `type` and `sampleRate` for each active lane. After the first authenticated
PCM packet establishes the queue timeline, the entry also contains unsigned
`streamConnectionID`, `timestamp` (NTP64), `timestampRawNs` (monotonic nanoseconds)
and `sampleTime` (RTP sample position modulo 2^32). The position advances from
the lane's timeline origin after its actual 40 ms discard-queue delay; it is
not a hardware playback counter. Unauthenticated packets cannot establish this
position. Failed/torn-down lanes disappear; fresh lanes start without timing
fields. Video and type130 are excluded.

Session SETUP's nonzero valid phone `timingPort` enables one timing request per
second. The reference's two-sample minimum RTT selection, eight-entry delay
filter, initial/large correction step and 1/8 small-correction slew align a
monotonic clock to the phone. Replies must come from the negotiated peer IP/port
and echo the pending request; malformed/duplicate/negative-RTT replies are
ignored. Incoming timing requests receive originate/receive/transmit timestamps
in the same domain. Without a valid timing port or successful synchronization,
NTP starts from local wall time and advances monotonically, matching xcertplay's
fallback. Control-session cleanup resets the clock. This does not establish
phone-clock synchronization or sound on real hardware.

The wire shape follows pinned xcertplay `8885cba`:
[AirPlaySession](https://github.com/shilapi/xcertplay/blob/8885cbaac72eba1c0882b8ecc5b9a5f6c7126950/shared/src/main/java/com/shilapi/xcertplay/airplay/AirPlaySession.kt),
[CarPlayMediaEngine](https://github.com/shilapi/xcertplay/blob/8885cbaac72eba1c0882b8ecc5b9a5f6c7126950/shared/src/main/java/com/shilapi/xcertplay/airplay/CarPlayMediaEngine.kt),
and [NtpClock](https://github.com/shilapi/xcertplay/blob/8885cbaac72eba1c0882b8ecc5b9a5f6c7126950/shared/src/main/java/com/shilapi/xcertplay/airplay/NtpClock.kt).
For these legacy type 100/101 formats, the audio service still discards PCM.
Type102/media uses the separate supervised QNX path. Feedback uses the
receiver's existing queue origin and delay rather than Android playback latency.

UDP policy: 42106/42107 for 100 data/control, 42108/42109 for 101. Normal PF
profiles and the existing diagnostic installer/restore own these permissions.
`build_wireless_bundle.sh` embeds audio in the receiver; no new binary or runtime
helper dependency is required. The C-built `/info` advertises only these two
output LPCM formats in eight explicit `audioType` rows: type 100 compatibility,
default and alert allow both formats; media allows 48 kHz stereo; telephony and
speechRecognition allow 16kHz mono. Type101 compatibility/default retain 16kHz
mono only. No input formats are advertised; `audioLatencies` contains the nine zero-valued xcertplay reference rows.
No measured playback latency or microphone support is claimed.
Rebuild the complete bundle after these changes, including its PF profiles.
The existing bootstrap reconstructs the complete dependency set after reboot.

Install, collect and restore with `./scripts/deploy.sh` and the native SI
bundle. This change itself does not deploy. Collection SUMMARY retains `audio_setup*`,
`audio_state` and `audio_cleanup` events: requested/accepted/rejected, listener
ports, format, authenticated packet/byte counts, sink delivery/discard, failures,
replays, gaps/drops and cleanup errno. `driver_bytes=0`, resource unowned and
helper absent distinguish reception from device writes and audible sound.

Run `scripts/test_wireless_audio_receiver.sh` for byte-exact receiver fixture
sinks and allocation rollback, plus `scripts/test_wireless_receiver.sh` for
sanitized encrypted-control/UDP/media integration. Python needs cryptography.
`check_wireless_audio_qnx.sh` compiles the isolated typed PCM adapter; the
receiver QNX build links the codec/session path. Neither proves HU playback.

The future playback boundary is `was_sink` -> supervised helper -> existing
`carplay_audio_service/pcm_output` adapter. Before connecting it, establish SI audio-resource
acquisition/release, route/ABI and actual phone/device PCM endianness. Opening
PCM alone is insufficient. Bounded IPC, backpressure and process supervision
belong to that future helper; microphone and additional codecs remain separate.

Video-enabled combined launches use `SECONDS=0` (service lifetime); ordinary
nonvideo probes retain a bounded duration. The receiver no longer terminates
a healthy CarPlay session seven minutes after startup. Explicit probe limits
are 10..600 seconds. Helper, iAP2, ACK, partial-frame and media-response deadlines remain independent.
The 45-second control establishment idle timeout applies only until an accepted
session SETUP; pair-verify alone does not complete establishment. Only a complete
handled control request advances its progress clock. Ready control data is read
before checking expiry; event/iAP2 traffic and fragments do not advance that clock.
`control_establish_timeout` reports the stage, reason and time without progress.
After session SETUP, control silence (with or without active audio/video) cannot
trigger this timeout. A completely silent established TCP connection therefore
remains allocated until another existing close condition occurs; a separate
liveness mechanism is outside this change. `receiver_lifetime` and `receiver_exit` identify this
policy and normal stop reason; SIGTERM and peer teardown still clean up owners.

## Immediate Bluetooth handoff experiment

`WIRELESS_BT_HANDOFF=1` embeds the separate P5092 native COMM client and reviewed
project configuration. Authenticated `disableBluetooth` with `params.deviceID`
starts it before type130/app.ready; teardown closes its ownership pipe and
requests mode Nothing. Default builds leave this option off.
See [client ABI, lifecycle, logs and validation](../../bluetooth_handoff_helper/README.md).
No `dio_manager` is launched. Type100/101 retain their discard diagnostic sink;
type 102/media uses the supervised AAC/QNX helper after native HMI readiness.

## Wireless central knob

Native DSICarplay postButtonEvent/postRotaryEvent callbacks feed the copied
session queue and encrypted AirPlay event channel as Eso_Knob hidSendReport.
Actual phone screen ownership gates input. Focus/client loss sends a neutral
report; release queue overflow closes the session. The previous Java raw key
listener and loopback TCP19803 implementation are removed.
See wireless knob.

## Buffered logging

Receiver, media handlers and handoff child supervision use the shared
`src/common/async_log.*` queue. Each complete record (including native DNS-SD diagnostics
and sanitized command names) is queued in memory and written by a separate
thread. The 64-record queue uses 4096-byte slots; full/oversized records and
write errors increment `WR async-log dropped-total`. The queue mutex protects
only bounded memory copies, with no filesystem IO under it. Shutdown drains
for at most 300ms; a blocked writer retains static storage until process exit.
The shutdown record includes `queue-peak` and `write-max-ms` for completed writes
(writer elapsed time, including scheduling). Regular file sinks use append.
Helpers running in separate processes retain their own diagnostic output.

`hmi_bridge.c` dispatches requests from the shared [DSICarplay provider](../dsicarplay/README.md) over the WLAN event connection.
`src/carplay_manager/profile/modes.c` provides the DSI/AirPlay conversion. The native SI
profile supplies the active provider. Research launches can select
`--dsicarplay observe|active`.
The same binary retains `--dsicarplay-probe SECONDS` for local/manual diagnostics,
without a separate package. It publishes observe mode without a phone session and captures
startService configuration and requestUI/button/rotary/Siri calls. Active mode applies
compatible configuration before /info or SETUP: initial requests, name,
night/RHD, physical dimensions and Bluetooth identities. The main display
supports 1024x480 with zero offsets and knob input; other geometry is rejected.
Touch geometry is captured without changing existing HID capabilities. Later
configuration is deferred until the next session. Actual ownership comes only
from phone modesChanged. Native input requires phone screen ownership and sends
a neutral report on focus/client loss. The legacy Java/TCP knob implementation has been removed. Full audio/service semantics and
full-session HU acceptance remain pending.
See manual test.

DSICarplay uses the unchanged stock COMM configuration. Its native agent adopts
stock `dio_manager` identity (351) as the explicit wireless replacement; the
executable remains wireless_receiver. An existing `/dev/eso/dio_manager`
endpoint blocks startup. No framework replacement/override copy is packaged.


### Native SI startup gate (2026-10-08)

Superseded on 2026-11-09: the CSI1 lease (BEGIN/CONNECT/READY/FAILED/RETRY/
PREEMPT/END) is removed. The manager's `wlan_receiver_session` supplies the
generation and receives LISTENING/STARTED/ENDED. Any attempt failure
(configuration, 9000 ms startup deadline, authorization loss) ends the receiver
process; the manager starts a new process with a new generation. The gates
below (configuration, delivered RECORD, encrypted transports) still decide
STARTED. The paragraphs below record the original lease design.
The `.service` marker file is no longer written: the service gate is receiver
state only (`handshake_permitted`), and the BT hook gates CarPlay Start (0x4301)
on the manager channel's `listener_ready`, not on this file.

In the native wireless-test profile, verified BT identity permits BEGIN/CONNECT.
The native owner sends CONNECTED after claim. A compatible HMI startService
configuration is copied for that attempt and client. Only configuration plus
owner ACK opens the `.service` marker, DNS-SD/connect-back and AirPlay acceptance.
The BT gate delays CarPlay Start (0x4301), allowing authenticated Wi-Fi parameters
earlier. READY requires owner/configuration, delivered RECORD reply within the
startup budget and verified/encrypted control/event transport without a known
network error. It closes the startup timer before type130 Identify/Auth and
subscriptions complete; their checks and bounded timeouts remain active. A
later protocol failure withdraws STARTED via FAILED/STOPPED/DISCONNECTED. The runtime
marker also carries BE64 attempt generation, allowing BT to re-arm 0x4301 after
a new configuration even when a brief gate close falls between poll ticks.
`network_tcp_attempt` and bounded `network_tcp_decision` include boot-monotonic
milliseconds, generation, the actual accept/reject reason, authorization/gate
state and startup deadline. Compare them with native BT `bt_startup` entries in
the existing loader log. These are userspace processing timestamps, not SYN
arrival or kernel backlog timestamps. TCP acceptance alone never creates READY.

Invalid configuration or the local 9000 ms startup deadline sends FAILED,
withdraws service, closes gates/transports and retains discovery. MMI-connect
sends RETRY; the receiver starts a new generation without old configuration.
A healthy owner's whole-session teardown also retains discovered association.
Reverse PREEMPT always stops the wireless transport, including diagnostic ignore.
Receiver shutdown, IPC loss, token revocation or spawning BT process death closes
IPC/END and retires discovery. Bootstrap RFCOMM close alone is not parent death.
The default listener marker remains independent. Exact serial availability for a
new phone and late gen-less COMM startService ordering still require HU checks.
Native strings use pinned libutil UnicodeString8 utf8 plus owned destruction;
ipl::basic_string remains restricted to the COMM Agent constructor. UTF-8 names
are encoded as UTF-16BE binary-plist strings when needed. See the lifecycle
research and manual HU test for the actual sequence and limits.


The full `/info` builder now requires a startService configuration. Before HMI
configuration, only a private deviceID/macAddress bootstrap record exists for
live interface MAC resolution; it is never exposed as a full phone profile.
There are no null-config defaults for main dimensions, physical dimensions,
initial modes, display name, night mode or RHD. Empty HMI name and zero physical
sizes remain empty/zero. The 1024x480/zero-offset/knob check is a compatibility
restriction for current renderer/HID, not a replacement value. Cluster geometry,
HID descriptors and independently established capability constants remain fixed.
An empty HMI Bluetooth ID list uses the live receiver Bluetooth endpoint identity.
`tools/wireless/info_profile_dump.c` constructs an explicit host-only fixture for
bundle inspection; it is not compiled into the receiver. Without an active
configured DSICarplay provider, no full profile or handshake is permitted.


### Video owner liveness

Selective video teardown immediately detaches the lane. Up to four retired owner
sockets drain in bounded nonblocking event-loop work until EOF or a 2000 ms
close deadline. Old owner events never modify a new lane; original generation,
screen and stream ID remain available in close diagnostics. A full session end
closes all active/retired owners immediately. Stream ID reservations survive
selective close until the full key epoch ends.

Video owner open retains its 2000 ms handshake budget, with cooperative poll
slices up to 50 ms. The calling receiver thread services retired closes while
waiting, without recursively dispatching the native manager or reporting
STARTED. Open cancels when the session ends or authorization is lost.
Phone control/event processing resumes after this bounded handshake. Lease and
startup policy are unchanged. The generated manifest identifies this behavior
as `video_owner_liveness=nonblocking-close-cooperative-open-v1`.


### Nonblocking SAP authentication

AirPlay `/auth-setup` starts a SAP child job and defers its control reply. The
main loop keeps servicing the native startup deadline, event/iAP and bounded
transport input while the phone waits. Control
requests queued behind SAP remain buffered until its validated response owns
the TX queue; buffers and encryption counters retain their existing bounds.
SAP output requires correct SAP1 framing, EOF and successful child exit. Its
38000 ms helper limit does not extend the 9000 ms native startup budget.

Deferred replies are bound to SI generation and a monotonic control epoch,
including fd reuse. Session cleanup cancels immediately, wipes result bytes and
reaps the child on later nonblocking ticks. Retired jobs cannot be overwritten
by a new session. `network_sap` lifecycle logs contain durations/reasons but no
SAP payload. Bundle marker: `sap_lifecycle=nonblocking-job-control-epoch-v1`.

### Main video refresh

Owner IDR events now retain the originating screen lane. `forceKeyFrame` uses
that display's negotiated UUID; cluster view changes remain cluster-only.
Retiring a lane clears its unsent IDR demand and drains late owner events
without applying them to a replacement stream. Encrypted records already queued
retain ownership until full write or session teardown. The video service bounds
startup/static refreshes; receiver logs CSeq, screen and stream identity.
Bundle marker: `main_video_recovery=main-uuid-idr-routing-v1`.

The iAP2 application bootstrap is ready after the active subscriptions; it no
longer sends StartHID, and Identification declares no HID component or 680x
messages (removed 2026-11-08 with the move to AirPlay Eso_Playback). The six
subscriptions include route guidance and phone lists. USB and WLAN now use the
[common application scheduler](../iap2/README.md) for priorities, subscription
completion and Stop. `ready=1` honors any negotiated link ACK.

Network wireless control uses a separate `iap2_carplay_state` from Bluetooth.
It validates `0x5702`, `0x4300`, `0x4e0d` and `0x4e0e`, retains early requests,
and sends bounded `0x5703`/`0x4301` replies after Identify/MFi and subscriptions. Only positive wireless CarPlay availability permits Start; negative
availability clears the pending Start. Malformed control fields fail the session.
Replies share the existing fragmentation, event socket-write and negotiated
link ACK machinery. Initial readiness waits for pending control replies too.

The BT launcher supplies `--wireless-config /tmp/wcp-iap-wifi-PID`, a private
read-only complete `0x5703` CSM containing the same embedded Wi-Fi credentials
and channel as bootstrap. This is protocol data, not a firmware configuration
override. Receiver validates and copies it before starting sessions; `0x4301`
uses its live bind address/listener port, advertised device ID, loaded pairing
public key and sourceVersion. No credentials appear in argv or diagnostics.
The option is omitted only by legacy standalone diagnostic/test callers.
Logs `network_iap_control` show receive validation; `network_iap_schedule`
shows application queueing and completion after full write/negotiated ACK; route visibility and audio SETUP remain manual HU checks.
Bundle marker: `network_iap_wireless_control=validated-5703-4301-wifi-before-start-v2`.

For buffered bootstrap requests, network control drains pending Wi-Fi replies
before sending Start. This matches the reference response order for the observed
0x5702/0x4e0e/0x4300 sequence. Bluetooth scheduling remains independent. This
is a bounded scheduling experiment, not a claim that reply order creates audio.

Native SI phone names are display metadata from the stock P5092 Bluetooth
Remote Name cache, matched to the authenticated phone's exact Bluetooth address.
The hook publishes the current-token `.name` record before authorization.
Since the lease removal (2026-11-09) the receiver no longer reads it or the
`.usb` serial record; both are unused until the hook side is cleaned up. The iAP2
`0x4300` wireless identifier is not a name. Missing cache metadata waits; an
explicitly empty cached name remains empty. Names never identify a saved row.
Rebuild the BT hook and embedded receiver together after this source change.

## Input scheduling diagnostics

`receiver_latency.h` owns fixed-size CLOCK_MONOTONIC stage/loop accumulators.
The main loop emits `receiver_latency` summaries every two seconds and on exit
through `cp_log_printf`. Each stage includes calls, summed elapsed time, maximum
elapsed time and that maximum's start timestamp. `select` waiting is separate
from handler time. Elapsed time includes preemption; it is not CPU time. The
`report` stage measures summary overhead. Stage intervals cover adjacent
checkpoints, including intervening housekeeping and failure cleanup.

Existing `dsicarplay=input_latency` queued/written records retain their CSeq
and timestamps. Queued records now add the first observed `wake_ns` and sampled
head-of-queue blockers: `wait_mode`, `wait_iap`, `wait_video`, `wait_space` and
`wait_not_ready`, with the most recently observed blocking CSeq per owner.
`wait_samples` counts blocked dispatch observations. These are flags, not
elapsed time attribution; requests behind the queue head do not inherit its
samples. Zero `wake_ns` means no notification drain observed that queued
request before dispatch, not zero scheduling delay. Written records add
`send_calls`, `send_eagain` and summed `send_ns` syscall elapsed time; existing
`write_ns` includes all time from output queuing to complete socket write.
Diagnostics do not change dispatch priority, encrypted framing or completion.

Analyze a saved collect directory locally:

```sh
python3 tools/wireless/inspect_input_latency.py /absolute/path/to/readback-collect.ID
```

The report accepts older captures, reporting unavailable blocker/syscall
observations as null. It never connects to the head unit. The measurement begins
at DSI admission: stock input processing before that point, phone processing
and input-to-frame response correlation remain outside its scope. Existing video
metrics cover source gaps, OMX buffer residence and presentation timing.

Type102 explicitly requires `audioType=media`, raw AAC-LC 48 kHz stereo, output
only. Nonzero peer `controlPort` is allowed; `dataPort` uplink is still unsupported.
The [audio service](../../carplay_audio_service/README.md) owns media UDP reception,
authentication/replay, timestamp ordering and codec/driver work for all audio
lanes. Receiver transiently reserves SETUP ports; the service binds them after
WAI v5 configuration. Only control IPC fd3 is inherited, carrying derived stream
keys and control/status, never audio units. One service lives for the control
session; independent lane CLOSE/failure preserves the others. Type100/101 retain
PCM discard. SETUP completes after actual lane preparation; media additionally
requires the selected HMI MEDIA ACK. Stream generations and CLOSE acknowledgements
protect immediate teardown/restart; session disconnect stops and reaps the service.
SETUP registers a DSI transaction, then the receiver configures the audio-service
lane. CONFIGURE prepares UDP and the decoder. Service READY schedules MEDIA
publication through updateMainAudioType; the receiver waits for the HMI ACK.
ACK authorizes WAI_START without waiting for phone audio ownership. START opens
and prepares the PCM driver; WAI_STARTED confirms success before SETUP 200.
Driver failure returns WAI_FAILED. Service preparation and driver preparation each have a separate 5000 ms
project budget. Successful stream preparation starts a bounded 5000 ms local
publication-dispatch budget. The first MEDIA publication starts a fresh 5000 ms
ACK wait; repeated notification delivery never extends it. Driver preparation
starts its budget after ACK, including START delivery and STARTED confirmation.
Only the ACK duration matches the observed stock main-audio wait. Session loss, a new generation,
or expiry cancels preparation and closes the lane. Owner loss during an uncompleted
HMI transaction still cancels it. After the MEDIA ACK has completed, owner loss closes
the playback lane but keeps the completed transaction reusable on the same live
session/client. Every fresh stream prepares the service, republishes MEDIA to
the HMI and waits for a new route ACK before starting PCM. An ACK for an earlier
completed stream cannot grant the new stream before its publication. Cancelled
unanswered transactions still retire the proxy.
Repeated HU ownership does not block a valid HMI grant.
See implementation/validation
and manual installation.

Type102 forwards validated `audioLatencyMs` to the service. The local supported
buffer policy is 0..1500 ms; zero/absent retains the 100 ms default. IPC v5 carries
this field and requires a matching receiver/service bundle. Compressed media
queue statistics are bounded by the 87-unit maximum; legacy admission stays at
16 units. Driver capacity and the independent HMI/prepare budgets are unchanged.

### Experimental Siri microphone

The observed type 100/speechRecognition input SETUP (nonzero phone dataPort,
0x40000000 Opus mono 48 kHz) now has a supervised microphone path. It uses the
phone-input HKDF key and a distinct native type 4 HMI transaction; success waits
for real capture preparation. Other microphone roles/formats remain unsupported.
See the deployment and validation notes.

### Steering-wheel Siri routing

The Java PTT hook suppresses native voice-assistant activation when CarPlay is
disconnected and routes connected presses through stock Siri commands. The native
provider implements `requestSIRIAction` and emits encrypted `requestSiri` commands
for PREWARM/START/STOP, even while the stock MMI owns the screen.
See voice-button routing for the
P5092 ABI evidence, tests and manual short/long/cancel validation.

Siri START reserves a queue slot for its STOP, including after START leaves the
queue. A lost/unqueueable STOP retires the session. The Java active-native-SDS
branch requests silent abort and starts Siri only after firmware END, with a
3-second timeout and a CarPlay lifecycle token to reject stale handoffs.

### Night mode and text-input state

The shared provider implements `requestNightMode(boolean)` (adapter slot 9).
It sends `setNightMode` with a Boolean `params.nightMode` through the wired or
wireless event queue, with the existing phone response/error handling.
Authenticated incoming `hidSetInputMode` commands update session-owned text-input
state; attribute 10 publishes it to HMI through typed reply slot 10. The initial
state and disconnected state are invalid, subscriptions receive confirmations,
and failed native dispatch retries. This reports input activation; character
transmission (`postCharacterEvent`, slot 4) remains unimplemented.
See the verified firmware contract.

## Type100 Opus ringing and bidirectional telephone audio

Explicit `alert`/`telephony` output SETUP accepts mono Opus16/24/48 and waits for
stock mainAudioType1/3 HMI ACK plus real helper PCM readiness. The supervised
helper decodes to the existing 16-kHz mono announcement/telephone adapter;
see [audio service details and limitations](../../carplay_audio_service/README.md#opus-alert-and-bidirectional-telephone-audio).
Other legacy output roles/formats retain their previous admission behavior.
Telephony input with nonzero phone dataPort uses Opus16/24/48 capture/uplink and
telephone playback under the same type3 HMI grant. Siri mode transitions do not
pause call capture; phone/audio ownership loss closes the lane. PCM telephone
input remains unsupported. `/info` reference masks remain unchanged. SETUP diagnostics now identify Opus separately from LPCM.

## Phone state publication

`iap2_tunnel_session.*` owns decoded Communications, Calls and Power snapshots
and delivers each authenticated CSM to the shared provider with an epoch.
`dsicarplay_phone_native.h` implements owned native Telephony/Call arrays on
the existing COMM thread, attributes 7/8, per-client confirmations, transition
queues and bounded retries. Power has a diagnostic consumer matching the audited
stock callback. Session end withdraws phone state; graceful TEARDOWN sends
matching Stops. No first-update wait is added to bootstrap.

See P5092 phone contracts, ABI and manual acceptance.
`sh scripts/test_iap2_phone.sh` tests codecs/state and the shipping native
publisher with a mock COMM ABI. `sh scripts/test_carplay_phone_java.sh` verifies
actual patched Java listener delivery against the saved firmware JAR.

`iap2_now_playing.*` also feeds cached TrackData, PlaybackInfo and elapsed into
attributes 3/4/5. `dsicarplay_now_playing_native.h` owns typed music publication;
metadata precedes elapsed to preserve the stock Java position reset contract.
See Now Playing ABI, lifecycle and manual checks.

## Cover art

The receiver uses the shared cover-art module for iAP2 file-session artwork,
asynchronous JPEG/PNG conversion and publication through DSICarplay. The retired `dio_manager` module
is no longer required. See [implementation, upstream comparison and manual checks](../coverart/README.md).

## Embedding in the unified manager

`receiver.h` exposes the actual receiver loop as
`wlan_receiver_run`. This subsystem always belongs to the manager and has
no executable entry point. The owner supplies a synchronized stop callback, explicit bootstrap PID
and optional legacy SI socket, and lends its DSICarplay provider. Core return
finishes session/helper cleanup but leaves the provider, logger, signals and
alarm owned by the manager. The owner initializes logging and ignores SIGPIPE;
it must join the receiver before reusing shared media/provider resources.
The manager passes a typed receiver configuration after validating the CSW1
bootstrap owner. Helper paths, including the audio helper, travel in that
configuration. The research executable and CLI-based fixtures parse command
line options in `tools/wireless/receiver_cli.h`.

`scripts/test_wireless_receiver_core.sh` uses an independent loopback iPhone
controller to exercise SRP/persisted reconnect, encrypted control/event/type130,
real MFi helper fixture signatures and audio UDP. The host fixture verifies the
borrowed provider remains usable and the owner's logger, SIGTERM handler and
alarm survive core return. This is not native COMM/HU validation. Production
launch ownership belongs to the SI-managed `carplay_manager`.

## Services sharing the native Agent

`dsicarplay_start_extended` accepts process-local attach/withdraw/detached
callbacks. Native initialization invokes attach only after the actual Agent
started event and provider registration. The coordinator withdraws the extension
before its one Agent shutdown, and invokes detached afterwards. Partial attach
still receives cleanup. Failure to detach retains the complete provider/native
context and owner lock until process exit. Legacy start uses no extension.
Host mode cannot supply a synthetic native Agent through this API.

The host sanitizer extension test covers lifecycle ordering, partial attach,
terminal retention and repeated withdrawal. The wake-pipe descriptor test runs
real `fcntl` operations followed by positive setter success, plus negative
failures at all four setup setters; ordinary and positive-success flags are
checked and failed descriptors close. The native owner lock is now close-on-exec.
`test_wireless_dsi_extension.sh` is also included in the DSI model suite.

The unified manager now links this core into its own development executable.
An explicit `wlan_receiver_session` replaces the legacy SI lease with direct
LISTENING/STARTED events and an immutable SI attempt generation. HMI configuration
and STARTED retain the actual protocol gates; no socket/lease readiness is forged.
Pair enrollment/verify may reconnect before session SETUP while retaining the
same admitted attempt. Session teardown ends this managed invocation; manager
reports native completion after core cleanup. The standalone receiver and the
external SI lease client were removed on 2026-11-09; one process serves one
managed session.

In SI-owned sessions the optional `wireless_receiver_session.listening` callback
receives the actual bound port and identity public key after listener/mDNS
setup, before WR_SESSION_LISTENING. It is the only listener publication: the
receiver no longer writes the `/tmp/wcp-ready-*` file (token, port, key, PID),
which nothing read (removed 2026-11-09). The single-instance lock stays
`/tmp/wcp-receiver.lock`, now derived from the gate path's directory. Bytes are borrowed for the synchronous
callback only; refusal closes the core through normal cleanup. The manager owns
authenticated endpoint delivery and native setup gating.

## Shared role instances (2026-11-22)

Audio streams now use the same session-engine registry and addressable teardown
for WLAN and USB. Different normalized audioType roles can coexist within one
numeric type. Same-key SETUP replaces only that instance; previously exposed
connection IDs remain subject to each transport’s existing epoch rules.
Native announcement, telephony and Siri transactions have independent state.
A type-only TEARDOWN is rejected when more than one instance matches.
See the contract, limits and host checks.

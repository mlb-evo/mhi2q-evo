# Wired AirPlay preparation

`sap.*` is a single-event-loop security adapter for the captured
P5092 wired profile. It owns one MSS1 helper per nonzero control epoch. It is
prepared and tested independently; no listener, DSICarplay provider, media start
or boot-chain change is enabled by these files.

Initialize once; start `usb_airplay_sap_auth` with the full 33-byte `/auth-setup`
body; poll with the current owner epoch until AUTH_READY; copy the validated
response into the owning control connection's TX queue. Repeated identical auth
in AUTH_PENDING/AUTH_READY reuses that job/response. A changed auth request or
new control owner must stop/reap and clear the old adapter before starting again.

Initial `SETUP et=16` passes full ekey/eiv buffers to `usb_airplay_sap_setup`.
Only the observed 16-byte forms are accepted. KEY_READY exposes the media master
key and initial IV; subsequent screen streams need wired stream-specific key/IV
derivation, not the wireless pair-verify DataStream key. Identical repeated SETUP
reuses cached material without advancing SAP CTR twice; a changed key/IV in the
same epoch is rejected. Only one initial master-key setup is prepared per epoch.

`usb_airplay_sap_stop` revokes and wipes owned auth/key/IV data immediately, then
poll drives cooperative termination and forced reap. Epoch mismatch cannot
produce an auth response or key for the new owner. The IPC plaintext copy is
wiped after the adapter takes the key. Returned caller-owned arrays must be
wiped by their owner on teardown. Never log request/response or key bytes.

The transport client is nonblocking, bounds per-tick IO and has a 38000 ms
operation deadline with 500 ms TERM-to-KILL grace. It binds reply operation,
request ID and epoch, fails on malformed/trailing data and unexpected helper
exit, and never replaces an unreaped child. Native spawn inherits the owner
process group and maps only stderr and the explicit channel. The helper receives
a fixed library/PATH environment without LD_PRELOAD or unrelated config state.

This stage does not infer success from HTTP response production: actual phone
acceptance, final AirPlay control ordering and stock SAP operations remain manual
HU validation. See `docs/re/firmware/p5092-wired-sap-preparation.md`.

`screen_keys.*` prepares screen AES key/IV from the authenticated 16-byte
master and all 64 bits of streamConnectionID: first 16 bytes of
SHA512("AirPlayStreamKey" + unsigned decimal ID + master), and independently
SHA512("AirPlayStreamIV" + unsigned decimal ID + master). There is no NUL in the
hash input, no HMAC/HKDF and no wireless pairing shared-secret substitution.
The security wrapper refuses stale/unready owners and wipes caller outputs on
failure. Initial SETUP eiv is not reused as the screen-derived IV.

Development build also supplies `libwired_airplay_security.a` (client/protocol,
security, screen derivation and vendored crypto objects) and a QNX link probe.
The archive consumer links the project async logger and QNX socket library.
The probe is a local compiler/emulation artifact, never an installation target.
A live listener still must own the socket and allocate actual session resources.
The initial controller below prepares request parsing and response ordering.

`control.*` owns the authenticated control connection through initial
SETUP and the subsequent session. It uses USB/control epochs, retains one SAP
context, rejects duplicate/malformed fields and consumes a complete request only
when its reply is queued. Its buffers are the shared `session/channel.*` channel
(user-approved, 2026-11-10, the WLAN rule): replies are queued and every complete
pipelined request is parsed at once; only helper work (auth, keys), server
resources for the session SETUP or a request lent to the session layer hold the
input. Authentication and the session SETUP take effect when their replies are
queued. A stream SETUP whose reply the session layer defers is parked
(`usb_airplay_control_session_defer`) and answered later; another stream SETUP
meanwhile gets 455. RECORD becomes delivered once the written byte count
reaches the end of its queued reply. Stop/revocation clears it and wipes buffers.
The former raw-input transfer API is removed; one controller retains framing
ownership for the whole connection. The 45-second no-progress bound is project
policy; fragments alone cannot extend it.

## Parent-owned wired network and native adapter

`../runtime.*` lives in the parent manager beside the shared Agent/DSICarplay
provider. The USB child owns only the driver, iAP2 link and Identify/MFi; after
AA05 it reports authentication to the parent. Network teardown/reap completes
before child cancellation. There is no separate wired-server build switch.
The existing embedded-helper build contract selects SAP helper entry dispatch
in the same executable; host tests check the actual fingerprint failure, not
just an arbitrary child exit.

`server.*` selects the UP carplay0 link-local address/interface index,
binds IPv6 TCP5000 and revalidates address/MAC/epoch. SI owns USB/NCM preparation;
this code never configures the interface or remounts a partition. Address retry
is 100ms with a 10-second bound. Port conflicts fail without stealing a listener.
Event TCP and timing UDP ports are real kernel allocations. Peer address/scope
and negotiated timing port are checked. Timing uses shared AirPlay definitions.
As on WLAN, the receiver is the NTP client: it sends a request every second to
the phone's SETUP `timingPort` and adjusts the shared clock from the replies;
incoming requests are still answered.
Discovery and retained SAP cleanup track their own child PIDs; an existing
DNS-SD daemon is borrowed and never signalled by this owner.

The adapter requires a valid, current HMI configuration and the same reviewed
geometry/input contract as wireless. After configuration, the shared
`CP_SERVICE_START_TIMEOUT_MS` budget applies. As on WLAN, native HMI readiness
opens once RECORD is accepted and the event channel is connected; native STARTED
additionally requires the RECORD reply to be delivered. The native publication
gate rechecks epoch/readiness/cancellation both at enqueue and AO execution.
Early modesChanged is cached and applied once native readiness opens. Full
TEARDOWN replies first, then withdraws readiness; media closes with the drained
session; late STARTED cannot escape.

`audio.*` adapts the common `session/audio.*` lane contract (shared with WLAN
since 2026-11-08) to PCM and `cp_audio_focus`: generation and native focus at
SETUP, helper start on the first CONFIGURE, repeated prepared publication,
WAI_PREPARE_MS/WAI_DRIVER_PREPARE_MS deadlines and retiring generations for
replacements. USB keeps its approved focus-loss resume, fixed ports and local
focus IDs. The microphone gate applies only after STARTED.

`session/command.*` supplies the incoming command decoder and modes parser;
USB supplies logging, cached/native state publication and BT admission.
`session/event.*` owns framing, CSeq and transactions. Every USB command completes on full socket write, as WLAN
application commands do; phone replies only get logged. Its plaintext channel
reports write boundaries to the common engine. `session/feedback.*` lists the
same eligible lanes as WLAN (started output lanes without stream error; duplex
lanes excluded) through USB identity/clock getters. The platform port
signatures remain unchanged.

## Session control and shared video backend

`session.*` binds fixed USB policies to the common `session/` core and routes
transport requests. Since 2026-11-08 USB follows the WLAN SETUP/TEARDOWN
contracts in `session/streams.*` and `session/lifetime.*`: stream entries are
applied in request order, a refused entry is skipped and the accepted subset is
returned (or the last refusal status); the reply is serialized at acceptance and
sent once accepted audio has started, with full rollback and 503 on failure.
Selective TEARDOWN answers 400 on an identity mismatch, remembers the last
identity after close and closes in request order; whole TEARDOWN replies first
and drains for at most 2 s. Control/listener/auth negotiation remains in
`control.*`/`server.*`. SETUP descriptors and audioType classification come from
the pure shared `airplay/setup.*` parser; the fixed USB table retains supported
types/selectors, PCM geometry and generic voice-context routing. Unsupported
audio/iAP stream requests return 461, not a success response with an unusable
port.

Type110 and negotiated type111 use the existing video service through scoped
CVR2. `session/video.*` owns open/admission, request wiping and rollback close.
USB detaches closed owners into the shared asynchronous close pool, as WLAN
does, and retains the last established identity/port after close; its adapter supplies IPv6 scope,
key/port policy and demand cleanup. Keys are derived from the retained wired SAP
master and all 64 bits of the stream ID. SETUP replies contain only the actual prepared type/dataPort. Crypto
IDs remain reserved through selective teardown and backend failures until the
control/SAP epoch ends; they cannot reset a stream cipher under the same key.
There is no process-wide fixed connection-generation table.

Initial SETUP grants requested altScreen/viewAreas only when the shared cluster
service is reachable. Video owner events use the common
`src/carplay_manager/profile/screen_commands.*` encoder, also used by WLAN, for
forceKeyFrame/updateViewArea. The event channel handles partial messages/writes,
monotonic CSeq, old replies, native request completion and bounded deadlines.
Every outbound command (UI, modes, Siri, input, media, video) completes once
fully written to the event socket, matching WLAN (user-approved 2026-11-08).
Phone HTTP/RTSP responses own no command: unnumbered and allocated CSeq replies,
including phone errors, are logged and ignored, so a late or duplicate reply
cannot complete a newer request; since 2026-11-10 no reply CSeq fails the
event channel either (WLAN rule). Event replies use the shared WLAN format
(`cp_channel_reply`: RTSP/1.0, Content-Type, "Diagnostic Stop" on errors)
instead of mirroring the request protocol. The event channel is a shared
`session/channel.*` queue (user-approved, 2026-11-10): replies and commands are
queued in order, every complete request is handled at once, and there is no
separate reply write timeout (command deadlines and socket failure remain). The
real-socket regression covers late input replies, UI phone errors and
changeModes replies without CSeq while main/cluster video remains usable.
Knob reports and native UI/mode/Siri commands use the shared `modes.*` encoders;
media buttons use the AirPlay Eso_Playback report, as on WLAN. A lost
input owner schedules a release. Service EOF/FAILED/ENDED retires its lane.

Orderly full TEARDOWN writes its control reply before closing the connection,
then the supervisor closes/reaps the USB child and reports STOPPED and
TEARDOWN_COMPLETE. Unexpected loss reports ERROR instead. No success terminal
reply is published while the child remains alive.

## Capabilities and validation boundary

The shared `carplay_info_build(..., CARPLAY_INFO_WIRED, ...)` owns the /info
dictionary; the wired-specific builder and duplicate schema constants are removed.
Bonjour uses the same shared feature/version helpers. Wired advertises
the user-requested stock P5092 mask `0x144440b80` (TXT `0x44440b80,0x1`)
and Bonjour `flags=0x4`, with shared wired/wireless sourceVersion `950.7.1`. This adds Rotate,
RedundantAudio, Audio AES/MFi-SAPv1 and UnifiedBonjour declarations to the
previous Screen/Car/Audio/PCM/unencrypted profile; it does not add corresponding
backend behavior. Wired audio remains plain PCM. Its 22-field profile includes
the validated HMI main display, cluster display with three viewAreas, playback/knob,
HMI-provided initial screen/audio modes and seven audio
rows: generic main/alt output (without audioType), main/default and main/media output at 48-kHz stereo, alt/default output
at 16-kHz mono, and explicit main speechRecognition/telephony input/output
at 16-kHz mono.
Each control owner retains its full HMI snapshot. Manufacturer, night/drive-side
metadata and the shared Audi OEM icon are also included. No AAC, buffered audio,
wireless pairing, telephony/touchpad HID or latency measurement is announced.
Native media buttons use AirPlay Eso_Playback. USB Now Playing, cover art and
phone/power updates use `../iap2_application.*`, sharing the application profile,
subscription encoder and phone decoders with wireless. Other stock declarations
have explicit stubs; see the common profile.
Wired `audioLatencies` reproduces the three saved stock rows: generic input/output
95000/80000 microseconds, and type100 telephony/speechRecognition input/output
85000/80000 microseconds. These are copied declarations, not measured project
pipeline delays. The wireless latency rows remain unchanged.
GET /info supports the saved plist request body, including altScreenURLs, before
and after SAP; malformed bodies fail before authentication is started.

Local verification:

- `scripts/test_wired_sap_session.sh`: retained SAP, control order, malformed
  feature arrays, partial TX, real IPv6/event/timing sockets, owner cleanup,
  DNS-SD daemon lifetime and positive QNX fcntl success.
- `tests/wired_session_test.py`: actual SAP/control -> CVR2 -> AES IPv6 -> real
  APV1 decoder-child channel with independent Python crypto and byte-exact output;
  failed/mixed SETUP validation, command errors, selector checks, ID reuse refusal,
  selective/full teardown and fresh session restart. Graphics/decoder executable
  and the firmware SAP backend are explicit host fixtures.
- `scripts/test_carplay_manager_shared_services.sh`: readiness/early modes/start
  deadlines and native adapter boundaries; `scripts/test_carplay_manager.sh`:
  actual supervisor/worker teardown and error replies.
- `scripts/test_carplay_manager_native_events.sh`: QNX/O2 native publication and
  queued callback cancellation under ARM emulation. Actual AO scheduling is not
  emulated. Full bundle build/manifest checks remain mandatory separately.

See shared media evidence.
No head-unit connection or on-unit validation is performed by these tests.

## Shared audio lifecycle preparation (2026-10-30)

The existing wireless service launch/STOP/TERM/KILL/reap path now lives in
`src/common/wireless_audio/audio_helper.*` and is used by wireless. This removes
the need for a wired copy of that supervisor. Lane state, heartbeats, generation
allocation and native focus remain with the transport adapter. Wired does not
yet start this helper or accept PCM SETUP; this increment changes no capabilities.

Offline stock `/info` extraction again confirms features `0x144440b80`,
sourceVersion `210.81`, type 100 input `16`/output `32784`, type101 input/output
`16`. This extraction retained the smaller bootstrap profile; the subsequent
screen capability increment
now advertises Screen/Car and the main display/knob/modes.
That difference is a hypothesis for the missing phone connection, not proof of
its cause. The saved ARM audio oracle also reconfirms the two PCM ASBD formats
and main/alt receive byte swapping without a cipher call. See the
preparation record.

## PCM ingress API (2026-10-30)

The common codec and private audio-service session now provide plain wired PCM
RTP parsing and IPv4/scoped-IPv6 queue/sink reception, exercised through actual
partial mock PCM writes. The shared queue remains the one implementation used
by wireless. The subsequent playback integration connects it to SETUP/focus
and WAI v11; see the
PCM ingress record.

## Wired playback integration (2026-10-30)

`audio.*` uses the common helper lifecycle/IPC and native provider callbacks
from `../runtime.c`; it never includes wireless implementation files. Mixed
audio/video batches follow the shared accepted-subset contract. SETUP waits for
real helper READY, native ACK and driver STARTED, and rolls back the accepted
streams of that request on failure. Global stream IDs stay reserved for the control epoch.

Loss of focus revokes readiness and CLOSEs the output; native grant retention
allows a fresh helper-lane generation to resume after focus returns. Selective
teardown cancels its native transaction and awaits CLOSED before another
CONFIGURE. Full stop retains the sole helper owner until server_reap, before
USB child cancellation/provider shutdown. Wired and wireless share the feedback
encoder; its clock is a software timeline, not a measured DAC clock.

Fixed event/timing/audio endpoints and the four complete PF replacements agree.
See playback details.

PCM microphone/Siri/phone behavior and native-role concurrency limits are in the
wired voice contract.

Wired now publishes type111 in `/info`; native explicit-peer AES ownership also
starts cluster presentation without Java connected=1. See the
alt-screen contract and validation.

## Initial audio ownership (2026-10-31)

`/info` now preserves both initial HMI resource requests. The earlier wired-only
screen filter discarded `mainAudio` even when native startService requested it.
The supplied wired capture reaches RECORD/video but retains HU audio ownership
and never opens an audio lane. Requesting initial audio ownership allows the
phone to select CarPlay audio; actual playback still requires an audio SETUP,
role-specific HMI ACK and audio-service STARTED. Manual HU playback verification
remains required. See the capture analysis.

## Follow-up wired capture (2026-10-31)

The new capture confirms initial audio ownership transfers, but still contains
no audio SETUP. Selector-free legacy PCM rows now complement the explicit role
rows, using only implemented output geometries. The user-provided root metadata
changes (statusFlags/extendedFeatures/keepalive/limitedUI) are preserved and
covered by profile tests. Their effect on phone routing still requires HU
verification. See the follow-up analysis.

## Request coverage and body diagnostics

GET/POST `/info`, POST `/diag-info`, OPTIONS/Public and GET/SET_PARAMETER now have
explicit controller handlers before/after SAP, retaining ownership across partial
TX. Case-insensitive suffix routing matches the saved stock/xcertplay shape.
GET_PARAMETER reads the HMI name or accepts empty keepalive. SET_PARAMETER accepts
empty keepalive, validates/logs nonempty binary-plist property/qualifier/value
requests, and returns 451 for unsupported properties without applying an imaginary
native volume/timeline change. Malformed requests return 400; unsupported content
types (including XML) return 415. There is no XML parser or native property setter.
OPTIONS lists actual methods only; `/diag-info` has the stock empty-200 semantics.

Incoming plist diagnostics include nested fields/types/sizes and allowlisted
protocol numbers, bounded by depth/node budgets with cyclic-graph protection.
Arbitrary string/data values and private key/identity/token subtrees are not
printed. Unknown command types retain their explicit error and now log their
params structure. See the coverage audit
for exact supported requests and remaining limits.

## USB Bluetooth handoff (2026-10-31)

The captured `disableBluetooth` command is now admitted on both control and event
channels, including the retained `disable-bluetooth` spelling. A valid unicast
MAC in `params.deviceID` is required before invoking the native adapter. As of
the user-approved 2026-11-07 alignment with WLAN, POST commands acknowledge
malformed/unknown commands, invalid modesChanged and unperformed BT handoff
with 200 and no invalid-input side effects. hidSetInputMode keeps explicit
validation/admission errors. An acknowledgement does not prove dispatch.
Identifiers remain redacted in diagnostics.

The wired parent forwards it to the smartphone service's native AO on the one
already-started stock `dio_manager` Agent. `bluetooth_native.h` registers the
pinned BluetoothSmartphoneIntegration reply and connects its typed mode proxy.
It reuses the saved helper ABI/UUID definitions and validates the proxy library
fingerprint and updateMode entry. Mode2 carries one requested address; mode0
carries an empty array. No separate Agent/helper process or private framework
copy is used for USB. Wireless retains its existing helper lifecycle.

The parent polls bounded proxy connection progress without blocking AirPlay.
Duplicates coalesce; another address cannot replace the active USB request.
Epoch/readiness/cancellation are checked again on the AO before dispatch. USB
withdrawal cancels a queued request or queues mode0 after an attempted mode2.
Mode2 is claimed before the native call so an error still requires cleanup.
Provider withdrawal drains queued events, disconnects/unregisters, then retains
all callback/native objects until owner Agent shutdown has joined its workers.
A pending event prevents early disposal. An undelivered mode0 is explicitly
logged as unconfirmed and falls back to proxy disconnect restoration.

`wired_bluetooth=connecting/dispatch/release` and `wired_bluetooth_reply state=...`
show actual progress. Request admission, zero dispatch result and an observed BT
state are distinct; none alone confirms profile disconnect, restored profiles or
an audible CarPlay route. Audio SETUP/focus/PCM START gating is unchanged. Manual
HU validation must establish whether this resolves the phone-speaker symptom.

## Generic wired PCM input (2026-10-31)

The wired profile now has nine audioFormats and nine matching latency rows.
Type100 without audioType, type100/default and type100/compatibility declare
input 0x10 and output 0x8010: mono S16 16-kHz capture/output and stereo S16
48-kHz output. Type101/compatibility joins the existing mono output rows; it
does not declare or accept capture. Explicit media and voice rows are retained.
No codec, type102/type103 or buffered-audio declarations are added.

For generic/default/compatibility main SETUP, 48-kHz stereo without peer dataPort
uses MEDIA. Mono 16-kHz chooses TELEPHONY when the validated modesChanged phone
entity is the controller, or SPEECH_RECOGNITION when the controller owns speech
and its mode is speaking/recognizing. Simultaneous phone/speech ownership is
ambiguous and returns 461. Capture without either valid voice context also
returns 461 before reserving stream IDs or changing lanes. This is explicit
project routing policy; the saved stock role parser does not establish a
telephony/Siri meaning for default/compatibility. No microphone route is guessed
from the format or presence of a peer port alone.

Mono output without a voice context uses ALERT on the main lane and does not
open capture. An accepted stream retains its selected native role; it cannot
silently switch an active HMI grant to another role. Existing role limits,
focus-loss cleanup, fresh-SETUP requirements and native ACK gating remain.
Siri capture requires the wired parent's current validated recognizing mode,
after the helper reports STARTED; speaking/unknown modes then pause capture.
The user-approved 2026-11-07 WLAN ordering allows initial capture before that
pause. Both transports retain later pause/resume without stopping downlink.

Independent literal profiles cover the nine selectors and masks. Real-socket
PCM/driver fixtures exercise generic/default/compatibility stereo plus alt
output, mono ALERT with no capture, both voice routes with actual RTP uplink,
missing/ambiguous modes rejection before mutation, Siri capture pause/resume,
focus return and teardown. Full native bundle checks remain separate from
manual acceptance of iPhone selection and the HU's 16-kHz microphone route.

### Wired PCM stream identity

PCM SETUP 100/101 may omit `streamConnectionID`, matching the saved stock
P5092 audio handler. Screens still require the ID for key derivation. Supplied
IDs remain integer-validated and reserved for the control epoch; an absent ID
is not an explicit zero and is not included in feedback. Native focus uses a
separate local generation on each audio preparation, independent of the wire ID.
See the evidence and regression contract.

### Wired type 103 buffered media (2026-12-02)

Wired `/info` advertises the same type-103 media format row as WLAN (AAC
bootstrap mask, extended index 23) and an empty `mainBufferedInfo`; the wired
session SETUP echoes `mainBuffered` in `enabledFeatures` when the phone offers
it (`wired_setup_enabled_features`).

`videoPlayback` (CarPlay video) is echoed the same way, only when offered, and
marks `core.playback.negotiated`; `/info` carries `videoPlaybackInfo` with
the live `videoPlaybackAllowed` value (valid Park and an acknowledged player
scope). The event channel publishes permission changes after negotiated SETUP,
without waiting for RECORD. Playback V2 SETUP, TEARDOWN and `/command` are
handled by the shared session engine, not by this adapter (see
[`../../session/README.md`](../../session/README.md)).

A type-103 SETUP runs the shared profile check (`../../session/buffered_setup.*`)
with the negotiated flag; a mismatch logs `buffered_setup rejected=profile`,
one `buffered_setup_field` line per numeric field and
`wired_setup_rejected type=103 reason=buffered_profile` (461). An accepted entry
opens the media lane (`WIRED_AUDIO_MEDIA`) of `carplay_audio_service` as a
buffered lane on the session's USB IPv6 tuple: TCP listener
`CP_WIRED_AUDIO_BUFFERED_DATA_PORT` (42112, `ports.h`) for the session peer
only, APAP or legacy RTP framing from `packetFormatAPAP`, and the SETUP reply
carries `dataPort` and `audioBufferSize`. The log line is
`wired_buffered_setup accepted=aac_lc_48000_stereo packet_format=apap|rtp`.
An absent `streamConnectionID` gets a local identity as on WLAN.

With legacy RTP framing the phone sends `SETRATE {rate, rtpTime}` and
`FLUSHBUFFERED {flushUntilSeq, flushUntilTS}` (2026-12-02 capture); the anchor
and flush bounds are RTP timestamps (see
`docs/re/firmware/p5092-buffered-aac.md`).

Buffered control (`SETMAGICCOOKIE`, `GETANCHOR`, `SETRATE`,
`SETRATEANCHORTIME`, `FLUSHBUFFERED`, `POST /rateandanchortime`) uses the shared
`../../session/buffered.*`. A command keeps the control request lent until the
service acknowledges it (or the bounded deadline closes the lane and answers
503); pipelined input waits behind it. Control during a deferred stream SETUP
is refused with 455 instead of being parked. Replies log
`wired_buffered_reply status=...`. The reviewed PF profiles open TCP 42112 on
`carplay0` next to the screen port. Host coverage:
`scripts/test_wired_audio.sh` (`run_buffered`); playback on the car remains a
manual check.

## Shared role instances (2026-11-22)

Audio streams now use the same session-engine registry and addressable teardown
for WLAN and USB. Different normalized audioType roles can coexist within one
numeric type. Same-key SETUP replaces only that instance; previously exposed
connection IDs remain subject to each transport’s existing epoch rules.
Native announcement, telephony and Siri transactions have independent state.
A type-only TEARDOWN is rejected when more than one instance matches.
See the contract, limits and host checks.


## Video Playback V2 settings transport

`settings.*` owns a separate IPv6 TCP listener on `carplay0`, port 42113,
streamID 2. Initial MFi SAP and `SETUP et=16` must complete before the server
binds the settings owner to the current USB/control epochs and IPv6 peer/scope.
Stream SETUP is admitted only after the sender proposes `videoPlayback`; its
negotiation remains enabled. A listener is bound before a successful reply is
queued. Settings and audio/video may be returned in the same SETUP batch.

The shared `airplay/settings_packages.*` parser handles the 32-byte package
headers, sequence-preserving `sync`/`rply` exchange, discarded bodies and 8 MiB
bound. USB currently feeds that parser directly, without the WLAN ChaCha record
layer. This USB record-protection choice is **not confirmed by an iPhone byte
capture**. DiPlay establishes the package format and encrypted pair-verify
path, not the legacy MFi SAP USB record format. Local macOS 27.2.1 (26B131)
AirPlayReceiver, UUID `1FB2523E-B429-3F71-9AD0-E1B3BF8B57FB`, has
`legacyPairing_SupportsChaChaEncryption` returning false and
`legacyPairing_DeriveKey` accepting only 16-byte output. These facts rule out
silently substituting the 16-byte screen master as a 32-byte WLAN key; they do
not prove that this phone sends unprotected settings packages on USB. A USB
PCAP is needed to validate or replace this record layer. This implementation
must not be described as phone-verified USB video playback.

Each tick bounds receive work and drains a bounded reply queue with partial
writes before consuming more input. Wrong IPv6 peers are rejected while the
listener remains available. Malformed input, EOF and selective TEARDOWN close
only settings; control, event, audio/video and iAP remain owned by their current
sessions. Whole teardown, USB authentication loss, interface change or epoch
change closes/revokes the channel. No bodies, keys or client instance UUIDs are
logged. Reviewed PF profiles open TCP 42113 only in the existing link-local
`carplay0` rule.

`scripts/test_wired_sap_session.sh` checks synthetic MFi SAP plus real IPv6
settings SETUP, fragmented sync/rply and pipelined packages, port conflict,
seed reservation, atomic/idempotent selective teardown, malformed channel
isolation, complete session cleanup, owner revocation and wrong-peer/scope
handling. It repeats server checks with real setter calls returning positive
success through the existing `fcntl` shim. `scripts/test_airplay.sh` also
checks the extracted parser with independent literal packages, maximum-size
streamed bodies and output refusal, and retains the encrypted WLAN vectors.

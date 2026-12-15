# AirPlay session core

This manager-private layer owns receiver state; pure wire parsing and encoding
belong in `../airplay/`. Neither adapter's channel, crypto identity, discovery or
platform provider belongs here.

Playback V2 forwards unsolicited native state to the negotiated phone event
channel on both USB and WLAN. `playing` requires the current native entry and a
confirmed DisplayManager take; a submitted play command alone is insufficient.
`paused` and `error` use the DiPlay message shapes. Unknown native, session and
display failures use its generic incompatible-asset code (-12927), without
claiming a network, decoder or DRM cause. Notifications carry the CPHB socket
scope and the successful PREPARE serial; a replacement, stop or session teardown
retires the preceding item's queued notifications. A terminal error can drain
before a failed CPHB scope reconnects. The queue is bounded and fails closed on
overflow. All messages share the event channel's increasing CSeq.

Both a stream-bound inner `requestUI` and the outer `requestUI` URL
`videoplayback:` target only the current native item. The request requires the
negotiated feature, Park permission, current native binding and the existing
display ownership checks. It does not open a URL or override a newer camera or
stock screen. These paths are covered offline; physical Cinemo frames and audio
still require the manual car test.

`audio.*` is used by USB PCM and WLAN audio. Both keep their lanes as
`struct cp_audio_lane` (stream fields plus state) and open, close and fail them
through the engine (`cp_audio_open`, `cp_audio_close`, `cp_audio_fail`); the
engine also starts the helper and fails/closes lanes on every fault with one
set of reason names, and writes the lane logs (`audio_started`, `audio_state`,
`audio_cleanup`). Transports supply only the CONFIGURE payload. It owns lane state, bounded helper
message dispatch, generation filtering, statistics, helper heartbeat/liveness,
CONFIGURE/START/CLOSE and post-STARTED capture PAUSE/RESUME transitions. The
engine borrows its owner's helper and state for one event-loop tick. Generation
allocation refuses exhaustion rather than reusing zero or wrapping.

Both transports follow one lane contract (user-approved alignment to WLAN,
2026-11-08): the lane generation is allocated at SETUP, after which native focus
begins; the helper is started on the first CONFIGURE. A replacement lane keeps
the previous configuration as `retiring_generation` and waits for its CLOSE
acknowledgement. Every tick runs focus poll, CONFIGURE, capture gate after
STARTED, repeated prepared publication once READY, START after granted focus and
the optional report. Deadlines are WAI_PREPARE_MS until READY and
WAI_DRIVER_PREPARE_MS from START; a whole-helper failure fails every lane and
drops pending acknowledgements. The engine validates every lane report itself:
nonzero stream generation, queue occupancy within `WAI_MEDIA_QUEUE_SLOTS` and
monotonic counters. Policies supply configuration/keys/ports, diagnostics and
failure reasons only. `cp_audio_close_releases` is the one focus-release rule:
a media grant survives focus loss and the phone's TEARDOWN of a started media
stream; other roles and every failure release their focus.
`cp_audio_lane_close` applies that rule and leaves a configured lane closing
while its helper runs; both transports close lanes through it.

`video.*` owns lane owner/port/identity state, CVR2 open/admission and secret
wiping and rollback close. Both transports share one owner-close contract and
one command-demand arbitration (user-approved alignment to WLAN, 2026-11-08). A
closed owner is detached at once into `cp_video_closer`: nonblocking, half-closed
and drained by four reads per tick until EOF, error or a 2 s deadline, with four
slots; a blocking owner open keeps draining through its progress callback and
session end closes what is left. `cp_video_demand` records owner events: a main
IDR goes first, then the cluster's latest view, IDR and zoom; cluster reads pause
while a zoom is pending; main view/zoom and unknown events are ignored. A
completed close job cannot act on a replacement lane. `cp_video_owner_close`
and `cp_video_owner_detached` log the shared `video_owner_close` diagnostics
(SI generation 0 on USB). `cp_video_demand_poll` reads one owner event per
readable screen and reports EOF, read error, ended or failed once; adapters
close the lane and keep their own diagnostics (USB still closes a failed owner
as `owner_ended`).

Adapters build the request (keys, address family/scope, UUID and port policy),
retain their admission checks and supply diagnostics. USB retains its last
identity and port after close; WLAN retains identity and clears the port.
Queued encrypted records still belong to the WLAN channel until a full write or
session cleanup. No platform-port signature changes are needed.

`buffered_setup.*` (`cp_buffered_setup_profile_matches`) is the one type-103
SETUP admission profile: AAC index/format, APAP, frame size, optional sample
rate/ports/isMedia/ct, `audioType=media`, a 32-byte `shk` and an optional string
`audioMode`, gated by the session's negotiated `mainBuffered`. As in DiPlay,
`audioMode` values do not restrict codec admission; a non-string value is still
malformed. The captured non-default value is unknown: diagnostics report it as
`other` without logging peer-controlled text. A mismatch logs
`buffered_setup rejected=profile` and one `buffered_setup_field` line per
numeric field, never key bytes. Expected values come from wireless captures;
both WLAN and USB admit on it. Adapters keep stream identity, listener and lane opening.

`buffered.*` (`cp_buffered`) is the shared type-103 control: stream identity
allocation, lane fields and the `WAI_CONFIGURE_BUFFERED` payload (explicit
IPv4/IPv6 bind and peer records), parsing of cookie/anchor/rate/flush
requests, anchor replies on the session NTP clock, and the one parked command
sent to the audio service with its acknowledgement deadline. Each adapter keeps
its listener port, the lent or parked request and the channel reply.

`event.*` owns command framing, monotonic CSeq and transaction/write
milestones. Plain USB and encrypted
WLAN provide queue primitives; WLAN still appends header then body through its
record layer and reports absolute encrypted-byte boundaries. Delivery callbacks
run in the original transport order.

The engine serves the event channel for both transports
(`cp_session_event_flush`, `cp_session_event_request`): written bytes complete
commands; phone replies own nothing and are only logged, whatever their CSeq
(the WLAN rule, applied to USB on 2026-11-10); /command goes to the engine and
every other request is acknowledged 200. All replies use one format,
`cp_channel_reply` (RTSP/1.0, echoed CSeq, Content-Type). USB native/input/video commands complete on full
socket write, like WLAN commands (user-approved alignment, 2026-11-08). The
unreachable WLAN response-based diagnostic mode was removed with it, so neither
transport has a phone-response deadline. iAP2 media delivery stays an adapter
callback.

`command.*` handles an incoming /command for both transports: plist/type
dispatch, text input and phone modes straight to the native HMI platform (the
native session buffers them until ready), modes resource diagnostics, and the
Bluetooth device address, validated before the transport's handoff hook.
Adapters keep only optional diagnostics and the handoff itself.

`feedback.*` owns enumeration and serialization through the existing feedback
encoder. Eligibility, optional identities, high-audio anchoring and clock choice
remain adapter getters. Independent literal vectors exercise command statuses,
CSeq/queue/write ownership and feedback fields.

`streams.*` owns the single stream-SETUP contract used by both transports
(user-approved alignment to WLAN, 2026-11-08): entries are applied once in
request order, a refused entry is logged and skipped, and the reply lists every
accepted stream; with nothing accepted the last refusal status is returned. An
exposed identity stays reserved even when its entry fails. The reply is
serialized when streams are accepted and sent after every accepted audio lane
has started; any failure rolls back all accepted streams and returns 503.
`cp_setup_pending` holds that batch (entry types/identities and the reply) for
both transports and runs the wait/rollback/send step; transports supply lane
readiness, entry close and the reply write. `cp_stream_ids` is the shared table
of identities exposed in one key epoch (32 entries, no reuse); the transport
chooses the key (wire ID, or the type130 seed) and the refusal statuses.
`cp_setup_reply_item` encodes one reply stream; each transport passes a fixed
field set per stream type. Per-stream admission and crypto/ports stay with the
transport.

### Playback V2 control sessions (2026-12-09)

CarPlay video in the car (iOS 27) is URL playback controlled over stream-130
remote-control sessions without a data socket. The session owns it for both
transports (`cp_playback` in `struct cp_session`):

- Negotiation: the transport echoes `videoPlayback` in the session SETUP
  `enabledFeatures` only when the phone proposed it and sets
  `core.playback.negotiated`; an unproposed echo reportedly fails activation
  (-6735). `/info` carries the current `videoPlaybackInfo.videoPlaybackAllowed`:
  a valid native Park report plus an acknowledged current Java player scope.
  The same dictionary includes the DiPlay-style `featuresEx` string (transport
  mask with bits 0 and 64 set, little-endian bytes encoded as Base64). Bit 64
  has no confirmed FCUP semantics. All seven optional `playbackCapabilities`
  are false. Audio-only handoff releases video without a dedicated player UI.
  Unknown gear, source loss or HMI disconnect deny playback. The shared event
  scheduler sends `setVideoPlaybackAllowed {params: {videoPlaybackAllowed}}`
  after negotiation and event readiness, including before RECORD. It retains
  early changes, coalesces queued updates, suppresses delivered duplicates and
  ends the session on a blocked-write timeout. Permission stays live while the
  capability profile is frozen.
- SETUP: with the feature negotiated, a Playback V2 entry
  (`ap_setup_data_kind` = PLAYBACK) is opened by the engine before the
  transport sees it. `cp_playback_open` allocates a session-owned streamID from
  3 upwards (above the iAP2 tunnel's 1,
  never reused in a session, 4 active and 64 issued at most: local bounds)
  and `cp_setup_reply_control_item` replies `{type: 130, streamID}` without
  `dataPort`. clientUUID is optional; a valid explicit hint retains duplicate
  detection (455 for an active one). channelID is opaque peer metadata and is
  never used as a numeric selector or ownership key. A request for a dedicated socket is refused with 461. The
  per-type duplicate rule does not apply to it, so the iAP2
  tunnel and Playback V2 coexist. Rollback closes it through
  `cp_setup_pending.control_ids`, never through the transport's type-130
  close (the iAP2 tunnel). Without negotiation every type-130 entry keeps the
  previous transport path byte for byte.
- TEARDOWN: a type-130 selector with an issued `streamID` closes only that
  session. Repeating the selector is idempotent. A Playback V2 `streamID`
  with the wrong type or one that was never issued rejects the batch with
  400. Type 130 without `streamID` keeps the legacy 461.
- /command: with the feature negotiated, `X-Apple-StreamID` in the Playback V2
  namespace routes to `cp_playback_command_dispatch` (invalid header 400,
  closed or unknown stream 404). It validates the outer
  `{params: {data}}` and the inner player plist (string `type`) and hands it
  to the port's `cp_playback_player`. The manager waits for the scoped CPHB
  acknowledgment. Typed message IDs are copied for playbackInfo/seek/property
  responses on the event socket. A NULL player answers 503. Only the message type and correlation are logged, never items or
  URLs. Other `/command` requests keep the legacy dispatch.

### HLS through the iPhone

For an HTTP(S) item with a UUID and either a streaming media type or an
`.m3u8` path, the manager gives Cinemo an item-specific loopback URL.
Other items retain direct playback. The loopback server accepts GET and HEAD
on indexed paths only. It rewrites nested playlists and quoted URI attributes,
follows up to five HTTP redirects via the phone and serves single byte ranges
from complete resources. It rejects encrypted playlists and does not request
content keys. When a master playlist declares AVC and AAC together, the relay
keeps those video variants and their rendition declarations. It preserves the
variant list when no AVC/AAC pair is declared. Logs show playlist structure
and signatures of received MPEG-TS or MP4 resources without URLs or bodies.

Before rewriting an ordinary master or media playlist, the relay parses
a copy using the pinned MIT ireader HLS parser in `third_party/ireader-hls`.
The resulting model supplies variant/rendition counts and media sequence,
target duration and ENDLIST diagnostics. Parse errors reject the resource.
The rewriter retains unknown tags. LL-HLS-only snapshots remain outside
the model's coverage.

The shared USB/WLAN event path sends `unhandledURL` with the original typed
item UUID and a new FCUP request ID. Only a response for the outstanding ID
on the owning stream can complete a load. An early seek gets a transport
receipt while the phone continues sending resources. Its player response is
sent only after the native seek acknowledgment. Stop, replacement, lost Park,
terminal error and session reset retire the relay and its outstanding requests.

Local limits are four concurrent clients, 8 MiB per framed resource response,
1 MiB per rewritten playlist and 8192 links within 4 MiB of URL storage.
The ordinary control buffer stays at 64 KiB. Larger resource messages use
temporary storage released on consumption or channel teardown.
`sh scripts/test_playback_ipc.sh` includes the loopback and encrypted FCUP
fixture. Phone support and Cinemo HLS decoding require an in-car check.

The P5092 vehicle provider records Park from the stock transmission-mode
notification. A saved P5092 report confirms mode 1 with validity 0x81 as Park.
The media path still needs verified audio/display routing and live validation
of gear-change timing.
The stock `DSIMediaPlayer.setPlaybackURL` requires an active media source.
`sh scripts/test_p5092_fileplayer.sh` exercises the shipped Media Java jobs
with host audio and hardware doubles, and runs the adapter under
`java_patch/com/luka/carplay/playback/`. The adapter queues one URL, waits for an
explicit play request and a stock session callback, and closes on permission
loss. PlaybackModule instantiates the adapter and native entry source on the
stock Media dispatcher.

The adapter accepts the implemented `NativeEntrySource` and supports
`seekToSeconds(int)` through the bound physical `DSIMediaPlayer`. Before stock
play, the source obtains an actual native counter fence through a private
preload extension. Only a newer entry with the confirmed ID/URL pair can bind.
Raw DSI ingress snapshots the originating request before dispatch, including
private replies that arrive after cancellation. A two-step ID/URL ticket
keeps request correlation separate from native IDs, which reset in CFPInitial.
Stock listeners are retained.
The pinned build-time seams expose the exact active stock session, physical
proxy and dispatcher; ownership is checked again immediately before seek.
Source failure closes the stock session. Permission is checked for each seek;
only Playing, Paused and Seeking admit it, with checked seconds-to-milliseconds
conversion and known-duration bounds. Admission is not decoder completion.

See the [Java component README](../../../java_patch/com/luka/carplay/playback/README.md)
for the private fence protocol, bounded lookup ownership, timeout and offline
checks. The Java bridge is implemented; the native preload is still not packaged
or loaded, and the manager/HMI Playback V2 command bridge remains outstanding.
A complete package rebuild therefore still does not activate this adapter or
absolute seek on the HU. Live DSI/native dispatcher ordering and URL seekability
remain unverified.

The native lookup bridge kernel is implemented separately in
`src/hook_media/p5092_entry_lookup.c`. It owns up to eight retained
native strings, keyed by track wrapper and native entry ID. Its intended capture
point is the submitted track descriptor, where ID and URL are already paired.
A lookup replies only when the requested, current, selected and captured IDs
all match for that wrapper. Capture failure retires an older tuple; exhausted
capacity refuses a new wrapper without evicting another one's tuple. Forget
and clear release retained strings. Its caller must serialize capture, query
and cleanup, and preserve the native shared-string lifetime through the reply.
It is a tested kernel with injected firmware operations. A separate preload
candidate and the native object adapter now live in [`../hook_media`](../../hook_media/README.md).
`sh scripts/check_p5092_entry_lookup_qnx.sh` checks QNX ARM compilation and the
eight-byte native shared-string layout; it produces a research library only.

A possible deployment route is the stock `medialauncher.json` controller
`media_app`, whose executable is `/mnt/app/eso/bin/apps/media` and whose `envs`
array is explicit. No replacement configuration or preload has been installed
or packaged. The intended reply route uses the existing DSI
`responseFullyQualifiedName`: stock MSP code at 0x36f340 calls helper 0x3329d8
with the client selector, 64-bit entry ID and retained string. That helper
selects the registered listener by client and invokes virtual slot 0x54.
This gives a concrete existing transport for a future FilePlayer handler;
the candidate replaces its data slot in process memory after fingerprint gates.
The installed stock FilePlayer and deployment configuration are still unchanged.
The Java bridge retains the originating request while the lookup is pending.
The candidate has compiled and passed bounded ARM emulation; it is
not included in the installation package or loaded on the HU.

The attach fast path can call `onActive` for an already selected, idle
route. The stock URL job waits for both URL acknowledgment and a ready
notification, then handles audible and idle audio differently. On close
the jobs stop the player, wait for the stopped callback, release audio, and
restore the previous source when there is no queued session.
FilePlayer seek starts a directional scan. The stock OnlinePlayer instead
clamps an absolute seek in seconds to the current entry's duration. Its
Media DSI controller converts seconds to milliseconds for `setEntry`.
The saved P5092 native Media image also implements absolute seek for the
FilePlayer URL session in Paused, Playing and Seeking. DSI event 6 stores the
64-bit entry ID and millisecond position. The FilePlayer compares both
words against its active URL entry and selected entry, rejects a negative
or out-of-range position, and submits the position through its track wrapper
to the Cinemo TrackPlaybackService SeekToTime job. The ID must come from the
current native media entry. The Playback V2 item UUID has a separate namespace.
The ID originates in native `CFPAbstractPlayerState::playTrack` at 0x304188.
For the pending URL request (23), the branch at 0x30435c increments the
64-bit value at native player +0x588 with carry. The track descriptor
constructed at 0x263f00 receives this ID and the requested URL together;
0x30427c submits it to the track wrapper. The saved diagnostic string confirms
the pair: `new entry: id=%lli, url=%s`. This is a confirmed association point
for a future bridge; the Java session cannot access it through its public API.
The public FilePlayer session API exposes position and duration callbacks
without that native entry ID. In the pinned Java image,
`MediaDSIPlayerListener.updatePlayPosition(long,int,int,int)` retains the ID
and converts position and positive duration from milliseconds to seconds.
Its deferred runnable `$21` resolves `controller.getPlayerListener()` when
it executes, then forwards `(entryID, positionSeconds, durationSeconds)`.
`FilePlayerContent$1.updatePlayPosition(long,int,int)` drops the ID and calls
the running job's `onUpdatePlayPosition(int,int)`. The state exposed to the
public FilePlayer session therefore cannot supply the native ID.

`FilePlayerContent.activate` replaces the controller's single player listener;
installing another listener would displace stock handling. Its
`responseSetPlaybackURL(String)` also discards the URL argument and only
acknowledges the running job. Neither this acknowledgement nor the first
position callback after opening a session establishes which URL owns the ID.
In particular, resolving the listener at deferred execution does not bind
that event to the listener or session active when it was queued.
The entry source combines the native association with a pre-play counter fence
and the active stock session, rather than assigning a Java generation to an
already arriving position update. Production hookup still requires loading the
native hook and wiring the adapter into the manager/HMI command path.

DSI `requestFullyQualifiedName(entryID)` is not a usable FilePlayer URL lookup
on this image. Its native entry point at 0x32c3b0 submits event 5 with the
requested ID. Handler 0x323e1c dispatches state slot 0x64. All ten exported
FilePlayer state vtables, including the abstract state, resolve that slot to
the empty `bx lr` function at 0x33061c. Merely seeing this method in the DSI
interface does not establish a response for a URL session. An implementation
must preserve the ID/URL pair at its producer rather than infer it from this
request or predict the counter in the client.

`sh scripts/test_p5092_fileplayer.sh` checks the pinned stock JAR's ID forwarding,
URL acknowledgement and deferred listener lookup with the host-only
`VerifyP5092FilePlayerEntry`, then runs the stock lifecycle and prototype tests.
The verifier checks bytecode; it does not execute the DSI event dispatcher.

`python3 -m tools.firmware.inspect_p5092_fileplayer_seek /path/to/eso/bin/apps/media`
checks the pinned image and selected ARM instructions, virtual table entries
and direct calls, including native ID creation and the FilePlayer name-lookup
handlers. The path runs from DSI `setEntry` at 0x32c288 through
FilePlayer state dispatch at 0x323e54, its Playing handler at 0x303b24,
track wrapper at 0x268940 and queued job at 0x1d6e6c, to the Cinemo
track seek boundary at 0x4a1c5c. URL seek execution on a real decoder,
stream seekability and network behavior remain unverified.

With the existing build's Unicorn dependency available,
`PYTHONPATH=build/host-python-deps python3 -m tools.firmware.emulate_p5092_fileplayer_entry /path/to/eso/bin/apps/media`
executes the saved native ID increment and descriptor constructor through
submission argument setup. Three synthetic vectors include low-word carry and
the 64-bit high bit. It checks that the incremented ID enters the submitted
descriptor and the original URL object is passed to the descriptor's string
copy helper. That helper is intercepted at the call boundary; Unicode copying,
allocation, live hooks, request/session correlation and IPC are not exercised.
The same emulator executes stock reply helper 0x3329d8 against synthetic
listener registrations: each of two clients gets its own listener with the
unchanged 64-bit ID and string pointer; an unknown client gets no callback.
The final listener is doubled, so actual DSI serialization and Java delivery
are still outside this check. Host lookup tests run with AddressSanitizer and
UBSan as part of `sh scripts/test_p5092_fileplayer.sh`.

WLAN implements the independent BB493F61 settings data stream alongside
its iAP tunnel. It gets streamID 2 and a separately bound peer-checked TCP
listener on port 42113, admitted only after `videoPlayback` negotiation.
The settings channel derives its own read/write keys from its seed, using
`DataStream-Salt<decimal seed>` and the existing input/output HKDF labels;
exposed seeds stay reserved across failed setup and channel closure.

The framing and acknowledgement contract follows DiPlay's
`VideoSettingsChannel.kt`: authenticated ChaCha records carry packages with
32-byte headers; a complete `sync` gets an empty `rply` echoing its eight
sequence bytes. Package bodies are consumed without retention or side effects,
with an 8 MiB bound. Authentication failures, queue overflow, EOF and selective
TEARDOWN close only this channel, clear keys and leave iAP intact. Outbound
replies use a bounded queue and nonblocking partial writes. No message bodies
or keys are logged. The settings listener is covered by the reviewed PF
profiles. The USB adapter owns a separate IPv6 settings listener and feeds
the same package parser directly; its record protection is not yet confirmed
from an iPhone capture (see `../usb/airplay/README.md`).

`sh scripts/test_airplay.sh` includes independent Python-cryptography wire
vectors, fragmented records/packages, sequence echo, invalid sizes and tags,
output refusal and counter exhaustion. The shared engine test covers a mixed
iAP/settings SETUP and audio-failure rollback. The synthetic iPhone in
`tests/wireless_receiver_test.py` also tests the actual encrypted socket,
repeated setup, seed reuse, selective TEARDOWN and continued iAP activity.
These are host checks; phone/P5092 validation is still required.

Overlay UI, feature bit 35 and TLS-PSK remain outside this profile.

TEARDOWN follows one contract for both transports (user-approved alignment to
WLAN, 2026-11-08). Selective TEARDOWN validates every selector before closing
anything; IDs and optional audioType select an instance, and a type-only selector
must be unambiguous (400 otherwise). Supplied IDs must match a known identity.
Closes run in request order, duplicate resolved instances close once, and
distinct instances of one type can close in the same batch. Closed instances
remain idempotent.
`cp_stream_teardown_lanes` does this over transport lanes with one `teardown`
log format; the shared session port resolves the instance, its last identity and whether
it is known, and the close itself. Whole
TEARDOWN queues the reply, marks the session closing, withdraws native and
application publication and arms a 2 s reply drain; media is released when the
drained or timed-out session closes.

`session.*` holds `struct cp_session`, the transport-independent session state
both transports embed as `core`: phase, RECORD milestones, event CSeq and
transactions, HMI sender, /info profile, pending SETUP reply, epoch identities,
screen lanes, close jobs, command demand and viewAreas. `cp_session_release`
is the one reset after the transport has finished HMI work and closed its
lanes; it is step 1 of the shared session engine.

`engine.*` routes the session requests of both transports
(`cp_session_handle`): phase admission, auxiliary requests, RECORD, TEARDOWN,
/feedback, /command and unknown requests. The transport passes a
`cp_session_port` with its reply, diagnostics, SETUP hook, RECORD write
boundary, TEARDOWN lanes, withdrawal, command policy and feedback entries, and
keeps its channels, handshake, /info and session SETUP. `cp_session_stream_setup`
runs the stream SETUP batch (parse, apply in order, reply items, deferred
reply, rollback); the transport opens each stream and reports readiness. The
event-channel scheduler (`cp_session_video_step`, `cp_session_command_step`)
writes one command at a time, screen commands before native HMI commands,
through the transport's `cp_event_port`.

`phase.*` is the session phase machine for both transports: IDLE, CONNECTED,
AUTHENTICATED, SESSION, CLOSING and ENDED with checked transitions, and the one
admission table (the WLAN rules: 403 before authentication, stream SETUP 400 and
RECORD 455 before the session SETUP, a second session SETUP ends the control
session, unknown requests 404). The phase is stored in `cp_session_lifetime`;
transports enter AUTHENTICATED through their own handshake and keep only their
channel I/O sub-states. See the
divergence audit.

`lifetime.*` owns RECORD queued/delivered milestones, the whole-TEARDOWN order
and drain/deadline decisions, and the control establish idle rule (45 s without
a complete request, only before the session SETUP, on both transports). Native HMI requests are admitted once RECORD is
accepted; STARTED waits for its response to be delivered; stream SETUP needs only
the session SETUP. Auth and channel/listener SETUP negotiation remain transport
primitives; no helper/provider is copied.

The production platform ports remain `cp_audio_focus`, `cp_hmi_platform`,
`usb_airplay_platform` and `cm_native_session` (`../native_session.h`). There are
no native-provider calls in
the core. The completed split and preserved transport policies are recorded in
the divergence audit.

`hmi.*` is the single outbound native HMI sender (take, synthesized releases,
media hold, encoding, completion) used by USB and WLAN; transports supply the
event-queue callback and keep readiness, CSeq and video commands.

`request.*` is the shared session request table (RECORD/SETUP/TEARDOWN,
/command, /feedback, OPTIONS, POST /diag-info, GET_PARAMETER, SET_PARAMETER).
/command and /feedback match by path on both transports; pre-session requests
(pairing, auth-setup, /info) and channel or authorization checks stay in the
transport.

`parameter.*` answers the auxiliary requests the same way on both transports
(user-approved, 2026-11-08): OPTIONS carries `Public:` with the supported
methods, POST /diag-info is acknowledged, GET_PARAMETER returns only
`name: <receiver name>`, and SET_PARAMETER refuses a valid property with 451
because no native setter exists. None of them was seen in saved captures.
`cp_session_auxiliary_route` classifies these requests by method (POST
/diag-info by method and path) and `cp_session_auxiliary` builds their status,
content type and body; transports keep admission, headers and request logging.

`profile.*` is the /info freeze rule (user-approved, 2026-11-08, the former
WLAN one): a newer HMI configuration generation replaces the profile until /info
has been sent or SETUP received; later generations are deferred to the next
control session. On USB an incompatible generation before the freeze makes
/info answer 503, as on WLAN.

`io.*` holds the shared nonblocking send/recv primitives: result
classification (retry on EAGAIN/EWOULDBLOCK/EINTR), output compaction/append
and input consumption with wiping.

`channel.*` (`cp_channel`) is the one buffered request/reply channel for the
USB and WLAN control and event sockets: framed input, a queued output buffer
with partial writes, socket diagnostics with a short request history, and the
optional ChaCha record layer that WLAN starts after pair-verify
(`cp_channel_secure`). Replies and commands are queued and every complete
pipelined request is parsed at once (the WLAN rule, applied to USB on
2026-11-10). The channel never opens or closes a socket; dispatch, reply
formatting and the record/event write boundaries stay with each transport.

## Role instances (2026-11-22)

USB and WLAN both use `cp_audio_slot`, `cp_audio_select` and `cp_audio_open`
for the normalized `(type, audioType)` registry and same-key replacement.
Pending SETUP readiness and rollback retain the exact slot and generation.
A different lane holding the same focus role refuses the open, except media
output streams (realtime 100/102 and buffered 103, `cp_audio_media_lane`): the
newer one closes the other (`media_handover`, either direction; USB capture
2026-12-02). The same applies to a different type on the same lane (WLAN 102/103,
car log 2026-12-03). That lane keeps the replaced stream's identity and ports
(`retired_*`) for its late TEARDOWN and while it retires.
See the contract and validation.

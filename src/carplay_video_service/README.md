# carplay_video_service

Standalone automatic CarPlay video controller. It owns the session lifecycle,
checks DisplayManager state through `dmdt_capture`, starts/stops the decoder and
maintains the initialization background. OMX remains in the decoder child.

| Files | Responsibility |
| --- | --- |
| `readiness.*` | Bounded `--wait-ready` IPC probe, no process lifecycle side effects |
| `service.c` | Entry point, connection state, preflight and child supervision |
| `session_control.*` | Service control IPC and incoming video state |
| `receiver.*` | Owner IPC server, TCP listeners, stream epochs and crypto setup |
| `screen_parser.*`, `video_pipeline.*` | Screen framing, decryption and codec/frame validation |
| `apv_stream.*` | Private APV1 delivery, cached configuration, IDR gating and view commands |
| `view_area.h`, `media_log.h` | View metadata and internal logging |
| `sources.list`, `main_sources.list` | Default sources and optional wireless type110 sources |
| `screen_aead.*` | Transport-independent HKDF/ChaCha20-Poly1305 frame authentication and decryption used by type110/111 |
| [`main_video/`](main_video/README.md) | Main MMI type110 receive, IDR scheduling and decoder lifecycle for USB and WLAN |
| `background.*` | Persistent initialization background |
| `renderer_child.*` | Launch and supervision of the always-on [maneuver_render](../maneuver_render/README.md) (displayable 98): log to `/tmp/maneuver_render.log`, 1–30 s exponential restart, TERM then KILL on shutdown |
| `resources/` | Embedded initialization images, previews and source artwork; see the [resource guide](resources/README.md) |

Top-level service APIs use `vs_`, types use `VS`, and constants/include guards use
`VS_`. Filenames describe responsibilities: screen parsing, video processing,
APV1 delivery, Java session control and the initialization background.
Shared `cv_*` contracts and decoder APIs keep their own namespaces.
The [main MMI modules](main_video/README.md) own type110 session lifecycle.

Shared intent, owner IPC and protocol definitions live in [common/carplay_video](../common/carplay_video/README.md),
and Screen support in [common](../common/README.md). Related programs are
[carplay_video_decoder](../carplay_video_decoder/README.md) and
[dmdt_capture](../dmdt_capture/README.md). Initialization images are compiled into
the service; they are not additional files to deploy on the HU.

Run from the repository root:

```sh
bash scripts/build_airplay_video.sh
python3 tests/airplay_service_test.py
python3 tests/video_service_handoff_test.py
bash scripts/test_airplay_alt.sh
```

The build produces `build/carplay_video_service` alongside the decoder and
capture helper. Host checks do
not replace on-unit validation. See the
automatic video runbook.

## Type 111 ownership

The service now owns the complete type-111 receive path for USB and wireless:
TCP listener/accept, framing, AES-CTR or ChaCha authentication/decryption,
codec/frame validation, view metadata and bounded APV1 delivery. `receiver.c`
contains the owner/event loop; parser/media code lives alongside it in this
directory. Only cross-component contracts and helpers live in
`src/common/carplay_video/`.

The manager USB and WLAN adapters request a stream over the private control
socket `/tmp/carplay-video-control.sock` (mode 0600, protocol `CVR2`). SETUP gets
success only after the data listener exists. An owner connection is an epoch;
closing it tears down its stream. One type-111 owner is allowed at a time. USB
uses explicit scoped local/phone endpoints with AES; WLAN uses its configured
IPv4 bind/peer with ChaCha. Both transports delegate type110 to the main service.

There is **no published APV1 socket or endpoint file** in this path. The service
creates a fresh socketpair for each decoder launch, passes its media end as fd4
(`--stream-fd=4`) and retains fd3 for existing child control/pulses. Cached codec
configuration is resent after restart, but dependent pictures wait for a fresh
IDR. Keyframe/view requests travel back over owner IPC to the original session.
Slow readers are disconnected; cipher state continues until the owner epoch ends.
Wireless media commands have a two-second response deadline. A missing reply
ends type111 without stopping the independent type110 stream or iAP session;
late/duplicate media replies are ignored by the adapter.

QNX AES uses the verified `AES_CTR_*` exports loaded from `libairplay.so` in the
service; no stock screen receiver or renderer is created. Host tests use
CommonCrypto with independently generated phone vectors. ChaCha uses the service-local `screen_aead` module. This still requires on-unit verification of loading the
firmware crypto library in the service process.

Native USB and WLAN type111 can start the renderer after the first authenticated,
valid AVC frame using receiver epoch token `0-<epoch>`. Explicit native USB
endpoints and WLAN ownership admit presentation independently of Java connection
state.
Clear config and TCP connection alone cannot start it. DisplayManager preflight
still refuses occupied displayable3; owner loss or authentication failure stops
the renderer. Java view/menu IPC continues to supply the existing layout controls.
Preflight belongs to the receiver epoch and survives the Java-to-wireless token
handoff within that epoch. Its successful result launches the decoder with the
current token. Owner loss or a new receiver epoch cancels preflight; a running
decoder also retains its launch-token check. Stop diagnostics distinguish owner/
presentation loss, receiver epoch changes and running-decoder token changes.
This implements cluster display startup, not stock SI/media integration.
Bluetooth bootstrap claims the private `.splash` CVR2 endpoint after the paired
iAP2/RFCOMM link connects, before MFi acceptance or video. Its held owner requests
splash only; it creates no media listener and cannot start a decoder. Closing the
owner removes that request. An accepted live wireless type111 stream can retain
splash ownership during the handoff to video.
The service combines wired Java connection intent and wireless owners into one
presentation permission. The paired Java patch receives `P` (show CarPlay
presentation), `V` (same permission plus validated AVC input for either transport), or `A` (idle)
on its CPMAP4 heartbeat (CPMAP3 remains supported for older clients). ScreenModule additionally requires the stock CarPlay ACTIVATING startup state
or a current session with V video status before selecting ctx81. P from a BT
splash owner, the Traffic map selection or an idle live service cannot take the
cluster. ACTIVE without video and cancellation return the stock map; navigation
may still compose its maneuver over the stock map in ctx82. CPMAP6 adds the VC cluster-map selection: with the stock map
selected the service receives type111 but runs no preflight or decoder
(VC map selection). Stock connected state remains separate;
only V supplies the additional common video readiness flag. EOF, timeout or
IPC failure revokes presentation for both transports; subsequent heartbeats
restore it after service recovery. Install the service and Java JAR together.

Build the manager, service and decoders together in the complete native-SI
bundle. The stock DIO AltScreen hook has been retired. The decoder supports
offline replay from an explicit `.apv` file.

Verification:

```sh
PAIR_TEST_PYTHON=/path/to/python-with-cryptography bash scripts/test_airplay_alt.sh
/path/to/python-with-cryptography tests/video_service_receive_test.py
PAIR_TEST_PYTHON=/path/to/python-with-cryptography bash scripts/test_wireless_receiver.sh
```

## Optional wireless type 110

Startup failures emit `video_start_failed type=110 operation=... errno=...`
before the terminal supervisor report. Socket/fcntl failures preserve errno
before cleanup; local validation uses errno=0 rather than an unrelated stale
value. Operations distinguish fd/alias/key/capacity validation, SO_TYPE,
getpeername, close-on-exec, decoder launch and session initialization. Socket
type/returned size and layer error codes are recorded without keys or payloads.

Main110 terminal reports also retain the APV delivery failure's sampled
monotonic time, oldest queued byte age in milliseconds, queued byte count,
delivery start and decoder readiness time, plus the queue age limit and
effective delivery age. These
values survive queue destruction and child reap. Queue age uses the owner's
last pump time when bytes were enqueued; it is a conservative residence-age
measurement, not phone capture time or end-to-end video latency. Comparing
readiness/failure timestamps distinguishes startup residence from a later
slow consumer. Startup permits at most5000ms before readiness and retains
the existing byte/metadata bounds. The500ms delivery deadline for each byte
starts at the later of its enqueue time and first decoder readiness. Original
enqueue timestamps remain intact for raw-age diagnostics; config/IDR order is
preserved. Later pump calls, partial writes and duplicate readiness cannot
extend that deadline. The effective delivery age is the value used for expiry.

Main110 receive failures retain a named `receive_error`, zero-based message
index (including config), header kind with an explicit validity flag, header
bytes received, declared body length, body bytes received, allocation errno
and sampled monotonic detection time. These fields survive parser close,
session cleanup and decoder reap; no keys, header dumps or payloads are logged.
`frame_validation` is the shared AEAD/NAL validator's aggregate rejection,
not proof of an authentication failure. `header_kind` records unsupported
values without assigning unconfirmed protocol semantics. Clean EOF reports
`none`; EOF inside a header or body reports `truncated_eof`.

Main110 recognizes type2 `KeepAlive`, type4 `Ignore` and type5
`KeepAliveWithBody`: it consumes the entire body under the existing 8MiB
receive limit, then discards it without emitting APV1 or touching config,
IDR state or the video AEAD counter. Type2 and type4 also accept empty bodies;
type5 retains the nonempty-body requirement. Incomplete EOF and oversized
bodies remain errors; other unsupported kinds still fail. Bodies are opaque
and are not parsed as plists. Independent host vectors verify encrypted video
before/after each supported control opcode with identical APV1 output for all
two-chunk splits and byte-at-a-time input. Real-phone continuation still
requires on-unit validation.

Build with `CARPLAY_VIDEO_MAIN=1 bash scripts/build_airplay_video.sh`.
The default is `0`: the main receive/supervisor code and its control listener
are absent. Keep this flag until the separate USB110 integration change.
The enabled build also produces `build/wireless_video_decoder`, a graphical
1024x480 main child. The automatic packager includes it and the installer
places it in `/mnt/app/root/hooks/`; it must accompany the enabled service.

The service owns TCP42104, peer checks, framing, HKDF/ChaCha, bounded APV1
socketpair delivery and graphical child supervision. This reuses the existing
service-private `main_video/` receive pipeline through `main_sources.list`;
it renders the main screen through managed ID59. The child follows the session
without a fixed duration.
Its configured executable is fixed by `VS_MAIN_DECODER_PATH`, not a client path.

Main owner IPC uses `/tmp/carplay-video-control.sock.main` (same CVR2 layout,
mode0600), independently of111. Both streams can run concurrently; each permits
one owner, closes on owner EOF and releases/reaps the child before acknowledging
teardown. An absent/disabled service yields SETUP503 without a fallback receiver.
Main receive does not depend on the Java cluster connection gate. Native wired
main110 uses the same main service with AES. Cluster111 native AES ownership
with explicit local/phone endpoints also starts presentation independently of
Java connected state; legacy wildcard AES retains the Java gate. See the
wired alt-screen record.

## Service lifecycle and readiness

`dsistartup.json:on_startup_normal` issues a detached `system-call` for
`carplay_video_supervisor.sh`. The project shell supervisor runs
`carplay_video_start.sh`, which checks the stop marker and dependencies,
sets the graphics environment and `exec`s the service. The native service keeps
its own singleton guard and PID file under `/tmp`. It has no custom framework
process ID or servicemgr restart policy.

The supervisor waits for its owned child and permits three retries, five seconds
apart, per invocation; it stops after exhaustion without resetting the HU.
Its exclusive boot-local lock prevents duplicate supervisors. A handled signal
stops/reaps its exact child and releases the lock. Forced termination can leave
the lock until reboot. The shell supervisor itself is not watched by servicemgr.
All runtime state/logs are under `/tmp`; firmware can remain read-only.

Bluetooth calls `carplay_video_service --wait-ready /mnt/app/root/hooks --main`
before publishing its receiver endpoint. This bounded command only probes CVR2
readiness on cluster, main and splash endpoints; it never starts/stops a process or creates a video stream. Busy lanes
count as healthy. USB owner IPC also does not launch the service.

Creating `/tmp/carplay_supervisor.stop` shuts down the service and its
children and prevents supervisor retries until reboot. There is no enable file:
the installed `dsistartup.json` starts the supervisor, and restore returns the
factory file. Ordinary USB disconnect leaves the service running. After an explicit
stop or exhausted retries, removing the marker alone does not start another
supervisor; reboot, or explicitly launch the supervisor after checking its lock.

The native marker `carplay-video-lifecycle=servicemgr-v1` remains the historical
identifier of the singleton/stop/readiness CLI contract; no native C behavior
changed in this shell/config migration.

Host checks: `python3 tests/video_servicemgr_test.py`,
`python3 tests/video_supervisor_test.py` and `python3 tests/video_readiness_test.py`.
The marker-only system-call succeeded on the HU. Actual detached cold-boot
service lifetime, IPC/graphics readiness, retry and shutdown still require HU
validation. See [startup ownership](../../deploy/servicemgr/README.md).

## Presentation activation

Startup prepares and paints background window 99. Both wired connection intent
and wireless owner state feed the service's common presentation permission.
Java selects ctx81 from that permission, and video3 covers background99 when
frames appear. Wireless starts at the established paired RFCOMM link, not at
the Bluetooth PIN dialog. With no remaining wired intent or wireless owner,
the service returns A and Java restores the stock context.

TCP19802 A acknowledges idle state, P requests presentation for either transport,
and V additionally reports validated AVC input for either transport. Lost or timed-out replies
revoke the permission for both transports. Host tests cover wired and wireless
splash, service loss/recovery and media gating. DisplayManager behavior still
requires P5092 validation.

Video readiness uses the current live receiver generation with at least one valid
AVC frame after transport-specific decryption/validation. It is not a hardware
decoder or GPU presentation counter. Java zoom requires this common readiness
flag and an applied ctx81, including for USB. Decoder startup ownership remains
transport-specific inside the native service.

### Optional main presentation

`CARPLAY_VIDEO_MAIN=1` always selects the graphical main child. The main
decode-only profile has been removed. The service passes
`--display --no-overlay`, logs `carplay-wireless-main-presentation=id59-v1`
and `video_connected=1 mode=mmi_display type=110`. Packaging verifies the
matching 1024×480 ID 59 decoder marker and requires `--main-presentation`.
Main presentation follows its owned live stream without a duration limit; EOF, cancellation and stall watchdogs still end the child. This does not add global
stock-video ownership, main focus or input handling. See the
main MMI runbook before a manual trial.

Graphical main availability has its own CPMAP4 reply flag and feeds the stock
TerminalMode menu through MainMenuBridge/MainMenuController. MENU releases main
ctx78 without stopping wireless or cluster ctx81; reselecting CarPlay restores
main presentation. Only an opening screen edge selects ctx78, never every
heartbeat. The missing wireless centre-console
input/audio output remain; see `docs/cluster/p5092-main-mmi.md`.

## Buffered logging

Controller, receiver and APALT media diagnostics use `src/common/async_log.*`,
also used through the decoder's existing `vp_log` API. Records are formatted
once and queued; only a writer thread performs sink IO. Each process has 64
4096-byte slots, bounded memory and a 300ms shutdown drain. Full/oversized
records and write failures are counted in `VS async-log dropped-total`; the
queue mutex is held only for bounded memory copies. Regular files use append,
preserving records when child and parent descriptors point to the same path.
Shutdown logs `queue-peak` and `write-max-ms` (completed-write elapsed time,
including scheduling). Checksum stdout and PID file writes remain synchronous
data operations. Standalone callers of the receiver API initialize the logger
before starting workers and stop it after joining them, as the test harness does.

## Cluster video cadence diagnostics

The cluster's APV delivery worker logs `APALT cadence` once per 30 s window
(reduced from 1 s on 2026-12-02; the decoder's `VP peaks`/`VP metrics` lines use
the same cadence with peaks over the whole interval) after receiving its first
validated AVC frame. It distinguishes received,
enqueued and fully socket-delivered frame rates, gate rejections, source gaps,
queue occupancy and enqueue-to-write age. Compare these monotonic windows with
`VP metrics` in the cluster decoder log; socket delivery does not imply that OMX
has consumed a frame. Quiet windows are included, configuration records do not
count as frames, and no payloads are logged. See
measurement boundaries and the saved-capture findings.

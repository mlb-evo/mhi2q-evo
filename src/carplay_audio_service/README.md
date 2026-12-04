# carplay_audio_service

Project-owned, manager-supervised process for one CarPlay control session, with
independent type 100, type101 and type 102 lanes. Artifact: `carplay_audio_service`,
statically linked to pinned, unmodified FDK AAC 2.0.3.
Build: `sh scripts/build_carplay_audio_service.sh`; ordinary native wireless
bundle builds/embeds it automatically and redistributes NOTICE/full codec source.

Private modules: `audio_session.c/.h` own bounded UDP reception, authentication,
replay checks and timestamp ordering; `aac_decoder.c/.h` wrap the pinned FDK
decoder; `pcm_playout.c/.h` own the common wired/wireless decoded-PCM queue,
startup accumulation, driver feed horizon and timeline recovery;
`speech_playout.c/.h` own Opus decoding, bounded PLC and coordinated speech reset;
`pcm_output.c/.h` own QNX PCM preparation, bounded partial writes,
underrun recovery and driver diagnostics. Shared wire/crypto definitions and
receiver/service IPC contracts remain in `src/common/wireless_audio/`.

Receiver transiently reserves SETUP ports, closes reservation sockets and sends
the addresses, ports, format and stream-derived output key over the wireless WAI CONFIGURE contract. This
service binds the UDP data/control sockets; SETUP waits for actual readiness.
Only control IPC at fd3 is inherited. No audio payload crosses IPC, and the
pairing shared secret remains in receiver. Transient key copies are wiped.
Service and stream generations reject stale messages. A new lane waits for the
previous CLOSE acknowledgement before reusing its ports.

The service starts lazily for the first accepted audio lane and remains alive
until the CarPlay control session ends, even when every lane has closed. A lane
failure or CLOSE preserves other lanes. Wireless legacy type 100/101 retain PCM discard and
feedback behavior; they neither open QNX PCM nor add voice/microphone playback.
Type102 CONFIGURE prepares UDP and the decoder before HMI publication. After
the selected HMI MEDIA ACK, receiver authorizes START; the service opens and
prepares PCM, then replies STARTED. SETUP 200 waits for that confirmation. PCM
preparation failure returns FAILED. Each lane waits for START before reading UDP. The select loop wakes on UDP or control readiness
with a 5 ms maximum scheduling tick, independently of receiver/COMM/DSI.
Control IPC remains serviced under PCM backpressure.

The helper configures AAC-LC ASC `1190` (48 kHz stereo), rejects unsupported
output/malformed frames, serializes interleaved signed S16LE explicitly and
negotiates the exact decoded format with `mpl5_dio_ent`. It retains complete PCM
slots across partial writes/EAGAIN, increments driver_bytes only from successful
driver return values, and reports decode and write counts independently. Decoder
concealment interpolation and limiter lookahead are disabled. Decoder reset on
an authenticated timestamp gap is explicit; malformed AAC fails the lane rather
than reporting concealed success.

Bounds: 2048-byte compressed units, 16 ordered service slots, 8 datagram capacity
budget per IPC endpoint, 16 PCM frames, 100 ms service reorder delay, 5-frame
PCM start/rebuffer threshold (106.7 ms, less than 341.3 ms PCM capacity), 2-second
driver stall deadline, 3-second IPC liveness. These are initial project policies,
not Android policies or the phone's latency hint. Wired LPCM timestamp gaps
are padded with bounded silence; wireless AAC retains FDK concealment.
FDK codec state is separately allocated by its pinned decoder; no unbounded
project queue, audio file, firmware codec ABI or runtime remount is used.

Every audio SETUP waits for service preparation; media also requires a matched
selected-client HMI ACK. Driver failure, ownership loss, peer disconnect,
malformed media and deadlines cancel the lane, wipe that lane’s buffers/keys and close its sockets. Parent death is detected by IPC liveness; no indefinite orphan.

`sh scripts/test_wireless_media.sh` runs independent literal vectors and sanitizer
host tests. Its `helper-MOCK-DRIVER` is a test executable, never deployed.
The integration test freezes the receiver loop for 800 ms and verifies that
all 13 literal AAC packets reach the mock PCM driver independently; it also
checks service exit after the 3-second parent heartbeat timeout, the START
gate and rejection of invalid-format/stale-generation configuration/control. Actual
sound/driver route and sustained CPU/memory alongside video remain HU checks.
The legacy integration suite also freezes receiver for 600 ms, tests immediate
CLOSE/SETUP reuse, and verifies that failed media PCM preparation preserves both
legacy lanes and the service PID. A competing UDP bind after reservation also
returns SETUP503 without disturbing established lanes.
See implementation.

`PAIR_TEST_PYTHON=python3 sh scripts/test_wireless_audio_load.sh --duration 120`
builds the sanitizer helper and runs sustained encrypted type 100/101/102 UDP
at 100/100/46.875 packets per second. Python requires `cryptography`. Raw AAC
comes from the independent fixture; legacy packets carry synthetic PCM. Every
tenth valid packet is replayed; the middle third adds twelve invalid AEAD packets
per valid packet. The test withholds IPC status reads for 800 ms while heartbeats
and UDP continue, with the production eight-datagram IPC buffer budget.
It requires exact authenticated/delivered counts, exact discard/decode/driver
bytes, rejection of every injected invalid/replay packet, zero queue drops/gaps,
bounded queue snapshots and successful independent CLOSE acknowledgements.
Logs and JSON counters are saved under `build/wireless-audio-load/`; `--output`
selects another directory. RSS and child CPU are reported (CPU includes tiny
`ps` sampling processes). Observed backlog includes stale IPC snapshots and is
not a latency measurement. This exercises the isolated host audio process with
a mock PCM driver, not HU routing, device performance or the receiver/HMI path.

Local validation on 2026-10-10: concurrent 180-second and 120-second runs passed.
The 120-second run used the production IPC buffer budget. Together they delivered
all 74063 valid packets, rejected 296244 invalid-tag packets and 7405 replays,
with zero queue drops, sample gaps or lane failures. Media wrote 57602048 bytes
to the mock driver. Sampled RSS peaked at 20768 KiB; child CPU plus sampling was
16.124 seconds for the 180-second run and 10.468 seconds for the 120-second run.
Both sanitizer processes exited successfully and reported zero lost log records.
These results establish this host workload, not maximum throughput or HU latency.

QNX PCM request and actual setup geometry are validated separately. The actual
fragment remains bounded to100ms; total actual capacity is bounded to200ms and
any positive reported driver byte maximum. A3072-byte/10-fragment setup at 48k
stereo S16LE is160ms capacity and is accepted despite a6144-byte request with
frags_max4. This is capacity, not measured latency. Exact PCM format/alignment
checks remain; wakeup_min/max and actual capacity are logged separately. The
reason for the driver's particular allocation is not inferred from these fields.

PCM playout diagnostics are bounded to lifecycle/terminal snapshots: after
prepare, first positive write, first EAGAIN/zero return, and driver stall/write
failure before cleanup. They report actual write/retry counters, last result and
saved errno, pending bytes and plugin-aware PCM status. Repeated retries do not
query/log status individually. A driver-progress timeout is labeled driver_stall
with generation/age/queued-frame metadata. Diagnostics do not change playback or
recover a stopped channel; accepted bytes do not establish audible DAC output.

MEDIA uses stock-compatible START_FULL. The helper feeds PCM ahead by at most the
actual negotiated buffer duration, with8 write attempts per tick and a yield on
no progress; timestamp gaps outside this horizon retain scheduling. Zero/EIO or
negative EIO triggers reprepare only when plugin status confirms UNDERRUN, up to3
recoveries per opened output. Pending suffix/offset survive; accepted prefixes
are never replayed. Reprepare does not reset the write-progress deadline. Driver/
plugin-held accepted tails may be lost, so recovery is not claimed gapless.

Media buffering now receives validated SETUP `audioLatencyMs` through WAI v5.
Zero/absent retains the local 100 ms default; values above the local 1500 ms
buffer policy are rejected rather than silently truncated. The compressed queue
capacity covers the selected delay plus bounded headroom (up to 87 units).
UDP receive buffers request 356352 bytes and report the actual kernel size.
The service drains up to 87 datagrams per turn and uses the configured compressed
capacity when deciding whether to wake on UDP. Periodic `audio_receive` logs show
maximum tick spacing, receive-budget hits and observed RTP sequence skips/reordering.
Sequence bits are outside AEAD AAD: these are diagnostics, never admission decisions
or proof of network loss.
AAC is decoded ahead within that buffered horizon; the PCM queue and negotiated
driver capacity retain backpressure. An empty application PCM queue does not
restart the five-frame startup gate while the driver is still running.
Contiguous AAC units may decode ahead, but a missing unit waits until its scheduled
presentation is within the local 200 ms driver lead. This leaves time for reordered
units to arrive instead of immediately committing silence at the full decode horizon.
The expected AAC timestamp advances by the accepted single-frame size (1024 samples).
Authenticated forward timestamp gaps up to one second normally use FDK
`AACDEC_CONCEAL` for each complete missing 1024-sample AAC frame. The decoder handle and
history are retained. Muting concealment (method 0) avoids interpolation delay;
substitute PCM comes from FDK rather than synthesizing full-frame zeros. Fractional
timestamp gaps are zero-padded without advancing FDK by an extra full frame.
Queue backpressure preserves exactly-once concealment. Larger discontinuities or
concealment errors fail the lane. This is a local output policy, not evidence of
retransmission. `gap_samples` reports substituted samples separately from actual
received-unit `decoded_samples`. Received decode errors continue only when FDK `IS_OUTPUT_VALID` reports usable
PCM with the accepted AAC-LC output shape. Otherwise the lane fails. Periodic
`audio_receive` diagnostics report `aac_concealed_units` and the last recovered
FDK error code. Missing-frame concealment does not increment this counter.

When a gap exceeds both the PCM startup window and negotiated driver capacity,
the decoded queue is empty, and the PCM driver confirms underrun, the service
clears decoder history and resumes from the first fresh AAC frame. The usual
PCM write path prepares and refills the driver with live audio. The
`action=resume_live` diagnostic records the skipped gap and monotonic time.
The clocked host model covers continuous and burst arrivals, concealment with
PCM still running, and live recovery after starvation. HU validation remains
required.

A head AAC unit more than 100 ms late (`WAS_STALE_MS`) triggers a media
rebuffer. The session keeps only units within one media delay ending at the
newest arrival, discards older backlog (`rebuffer_drops`) and schedules that
newest unit one media delay ahead. The helper's media reset revokes queued PCM,
the prepared driver backlog and FDK history (`AACDEC_CLRHIST` on the next unit);
the log line is `audio_media_rebuffer`. The earlier rebuffer anchored on the late
head and kept the whole stall as added delay. Once the backlog exceeded the
buffer, every live unit was beyond the 2000 ms admission horizon
(`WAS_TIMELINE_AHEAD_MS`) and playout stayed silent for the rest of the epoch.
This was observed on P5092 on 2026-11-11: the driver accepted data slowly
around 66 s, then `queue_drops` grew with `compressed_queued=0` until the phone
sent TEARDOWN about 20 s later. `tests/wireless_compressed_session_test.c`
replays a 2.5 s sink stall on a live stream and requires resumed delivery
without timeline drops. Why the driver was slow is not yet established.

## Siri microphone input

The service also owns an experimental type 100/speechRecognition input lane:
mic2_dio nonblocking S16LE mono capture, portable fixed-point libopus 1.6.1,
20 ms Opus frames captured/encoded at 48 kHz and encrypted RTP to the phone.
Opus48 uses 96 kbps and RTP timestamp step960; the observed Siri24 profile
uses 64 kbps and step480. Input format does not change the capture device rate.
CONFIGURE prepares sockets/encoder; START opens capture only after a matching
native type 4 HMI ACK. IPC keeps input metadata and transmit counters separate
from playback counters. A device/format failure aborts readiness. No samples or
keys are logged. See the validation and limitations.

Host checks: scripts/test_wireless_microphone.sh uses synthetic capture and a
real encoder/decoder. scripts/build_carplay_microphone_service_host.sh produces
an explicitly named MOCK-CAPTURE helper that must never be installed.

Media recovery retains its lifetime underrun counter for diagnostics, but the
three-attempt failure budget applies only without a successful refill of the
negotiated driver buffer. A complete refill starts a fresh recovery episode;
continuous underrun/prepare failures still close the lane. Reprepare retries
the retained unaccepted PCM suffix immediately within the bounded service tick.

The type 100 speechRecognition lane is now bidirectional: separate stream-derived
keys, shared advertised UDP port, authenticated Opus receive queue and real
libopus decode to 16-kHz mono S16LE on ann4_dio_voice. Both devices start only
after native type4 ACK. Speaking pauses capture while preserving response
playout; recognizing resumes without resetting the encryption nonce. See the
Siri deployment guide for remaining hardware validation.

## Opus alert and bidirectional telephone audio

Type100 with explicit `alert` or `telephony` accepts mono Opus16 (`0x10000000`),
Opus24 (`0x20000000`) and Opus48 (`0x40000000`). Receiver maps these roles to stock P5092 main audio
DSI types ALERT=1 and TELEPHONY=3 (see the saved firmware audio-gap research).
CONFIGURE prepares the decoder/sockets; only the selected client's matching
HMI ACK permits START, PCM preparation and SETUP 200. Output uses the existing
16-kHz mono S16LE adapter: alert on `ann3_dio_ann`, telephone on `tel2_dio_phone`.
These route choices require HU sound validation. RTP scheduling/feedback retain
the negotiated 16/24/48-kHz clock, independent of the decoded PCM rate.

Type100 `telephony` with nonzero phone `dataPort` also opens the existing
`mic2_dio` 48-kHz mono capture and pinned Opus encoder. It transmits encrypted
20-ms Opus units using the negotiated 16/24/48-kHz RTP clock and separate uplink
and downlink stream-derived keys on the SETUP reply UDP port. Both capture and
telephone playback wait for matched mainAudioType3 ACK and driver readiness.
Output-only telephony and alert do not open capture. The single type 100 decoder
state is reused mutually exclusively with Siri. Speech recognizing/speaking
changes do not pause telephone capture. Losing phone or audio ownership closes
the call lane. Actual call routing and audibility remain HU checks. Existing
diagnostic LPCM lanes retain their discard behavior.
Opus/default, type101 Opus and unknown masks remain rejected. Advertised reference
masks still include unsupported formats; this change does not claim full mask
coverage. Audio latency uses the existing bounded non-media receive policy.

WAI v9 uses the former configuration reserved word for a validated output-role
enum and permits TELEPHONY + input; old v8 messages are rejected.
Stream-generation cleanup destroys the
Opus decoder, PCM output and pending bytes before another main lane begins.
Authentication, replay checks, ordered reception and partial-write/backpressure
handling share the existing Siri path. Losing audio focus cancels the output
transaction; speech mode changes affect only Siri capture.

`sh scripts/test_wireless_microphone.sh` covers all six role/rate combinations
with real libopus, independent literal Opus silence, mismatched ACKs, invalid
keys/replays, PCM partial writes/EAGAIN, cleanup/reuse and audio ownership loss.
These host mock-driver results do not establish audible routing or phone behavior.

The microphone/receiver suite additionally exercises bidirectional telephony16/24/48:
no uplink before the telephone ACK, authenticated uplink nonce/timestamp steps,
real encoder/decode, separate-key and replay rejection, continued capture during
Siri speaking, CLOSE reuse and phone-ownership loss. PCM telephony input and the
remaining reference format bits are still unsupported.

Opus16 uplink retains 48-kHz capture but caps encoded bandwidth to wideband with
an internal 32-kbit/s bitrate policy. Its nominal 16-kHz RTP clock (320 ticks per
20-ms packet) still requires confirmation from a phone/HU capture; see the
Opus16 evidence and validation scope.

Telephone PCM requests START_FULL to avoid starting a 16-ms driver fragment
before the next 20-ms Opus unit arrives. Initial startup and underrun reprepare
both wait for negotiated-buffer refill (160 ms in the observed 512x10 setup).
Microphone capture keeps its HMI-gated startup. The user confirmed one successful
Opus24 conversation in both directions before this fix; the new startup policy
requires HU validation. `scripts/test_wireless_audio.sh` includes the deterministic
phone consumption/startup/reprepare regression.

## Plain wired PCM receive preparation (2026-10-30)

`was_init_pcm` reuses the private session's bounded UDP/timestamp queue and PCM
sink for the stock unencrypted fixed-header RTP profile. `wac_pcm_open` performs
stateless BE16 → LE16 conversion for 16-kHz mono and 48-kHz stereo. Peer storage
uses the common scoped address contract, including exact link-local IPv6 scope.
Port and SSRC pin only when a structurally valid packet reaches the queue;
sequence duplicate suppression is committed after timeline/capacity checks.
Plaintext `received` counters remain distinct from authenticated wireless bytes.
The constructor is selected by trusted adapter code, never packet contents.

`scripts/test_wired_pcm.sh` drives actual IPv4/IPv6 sockets through the shared
queue and real `pcm_output_sink`, collecting byte-exact partial mock driver
writes. It covers both formats, order/wrap, wrong source/SSRC, duplicate and old
sequence rejection, malformed packets, timeline/capacity rejection without replay
poisoning, close/restart, scope checks and positive QNX fcntl success. The regular
wireless audio script includes this test.

The preparation is now connected to wired WAI v11 CONFIGURE_PCM, manager
SETUP and native focus. See the wired playback contract.
The ingress-specific evidence remains in the
PCM ingress record.

Receiver reservations now exclude ports claimed by active/closing/retiring lanes
before the service binds them. This prevents a replacement lane's still-owned
port from being handed to a different lane during asynchronous CLOSE/CONFIGURE;
actual service readiness remains required after releasing reservation sockets.

## Wired PCM output

WAI v11 CONFIGURE_PCM binds the explicit scoped data/control endpoints and
prepares the shared PCM receiver without opening an audio device. MAIN accepts
48-kHz stereo S16LE and selects `mpl5_dio_ent`; ALT accepts 16-kHz mono S16LE and
selects `ann3_dio_ann`. START opens/prepares the exact PCM geometry only after
manager authorization by native audio ACK. STARTED follows successful driver
preparation. Data uses the stock BE16-to-LE16 parser, bounded queue and existing
PCM output ownership. Each lane has its own output object and statistics;
plaintext packets are never counted as authenticated.

Partial writes are retried within the existing per-tick write budget while
progress continues; EAGAIN yields to IPC. CLOSE retires the data/control sockets
and driver before CLOSED. Service/lane generations and deadlines reject stale
commands. Wireless AAC/Opus paths retain their original configuration and sinks.

`scripts/test_wired_audio.sh` exercises the actual parent controller, WAI helper,
IPv6 RTP and driver boundary with explicit SAP/native-focus/driver fixtures.
It covers ACK-gated SETUP, both simultaneous outputs, feedback, focus return,
selective teardown/re-SETUP, driver/focus/bind failures, helper death and pending
setup cancellation. Actual routing/audibility remain manual HU validation.

## Wired PCM voice and capture

CONFIGURE_PCM now includes an explicit role and optional phone dataPort in its
72-byte payload. Main speechRecognition and telephony use16-kHz mono PCM with
ann4_dio_voice and tel2_dio_phone respectively. When a phone destination is
present, the existing microphone adapter prepares16-kHz mic2_dio at START and
sends plain BE16 RTP through a duplicate of the same bound data socket. Neither
Opus nor a cipher is used for wired PCM. Siri capture pause retains the output
and RTP state; telephone capture ignores Siri speaking transitions. WAI v11 is
required; the wireless CONFIGURE schema remains unchanged. See the
voice contract and hardware limitations.

## Shared wired/wireless PCM playout

Wired LPCM and wireless AAC now feed the same `pcm_playout` queue and tick
function. AAC retains its decoder and concealment before queue insertion;
wired LPCM copies complete decoded packets and fills forward timestamp gaps
of at most one second with silence. Gap insertion resumes under bounded queue
backpressure without repeating an accepted prefix. The queue owns its bytes
independently of the receive slots. Opus speech output is unchanged.

Both paths accumulate about 106.7 ms of PCM before startup (five AAC frames,
converted to samples at the lane rate), or start after the same timeout when
fewer samples arrive. The driver is fed ahead within its negotiated capacity;
its backpressure bounds consumption. After a genuine underrun, the existing output adapter retains the pending
packet's unaccepted suffix, while the shared
playout tick reanchors presentation to the pending packet and refills the
driver. CLOSE wipes the queue and closes the driver for that lane.

The existing LPCM late-receive recovery discards the driver queue
(`snd_pcm_plugin_playback_drain`, falling back to the blocking flush only if a
firmware libasound lacks that export) before revoking both application queues
and partial-write ownership. It then discards every datagram already waiting in
the UDP socket, across ticks if needed, until the socket reports empty. Only the
next fresh arrival starts new receive timing and PCM startup accumulation on the
same lane/socket. Source pinning, SSRC and replay state survive; sequence
diagnostics restart so discarded backlog is not reported as network loss. A
failed discard/prepare is terminal. See
the 2026-11-07 recovery capture.
This keeps a bounded recovery gap without the direct-to-driver path that could
repeatedly starve output after a reset. No resampling, measured DAC clock or
fixed ppm correction has been introduced.

The first 2026-11-01 P5092 capture closed LPCM at 101 ms lateness after roughly
347 seconds. The subsequent capture exercised the earlier flush/restart fix:
two resets in one lane preceded 17 underrun prepares; a replacement lane ran
about 567 seconds before another reset, followed by 110 underrun prepares.
Its delivered sample slope was about 113 ppm below nominal relative to host
time. This is an observation, not a hardware clock measurement. iAP2 Now Playing
updates stopped before those audio resets; that separate issue is unresolved.
Raw captures and media remain private under `local_logs/`.

Once per second, `audio_pcm_timing` reports receive timing, PCM queue depth,
silence samples and underrun recoveries alongside driver snapshots. Recovery
logs include both receive and PCM queue depths. No PCM or peer identity is logged.

`scripts/test_pcm_playout.sh` runs the real queue/output adapter against the
consuming P5092 driver model with virtual time: twelve minutes with a slow
source and reset; a timestamp gap and one recoverable underrun; and twelve
minutes through the actual UDP/session queue with a 240 ms scheduling pause.
It asserts continued hardware-model consumption and no repeated underrun loop.
`scripts/test_wireless_audio.sh` includes this test. Host behavior does not
establish audible quality or on-unit validation.

Validation: `scripts/test_wireless_audio.sh`, `scripts/test_wired_audio.sh`,
`scripts/test_wireless_media.sh`, `scripts/test_audio_playout_local.sh`,
`scripts/test_pcm_playout.sh`, `python3 tests/deploy_test.py`, and the Docker
clang-format 16 check passed locally. Wireless consuming-driver scenarios
(continuous, bursts, timestamp pause, damaged AAC) recorded no underruns.
The deterministic LPCM UDP scheduling-pause case recorded one underrun during
the forced pause and no repeated underruns over the remaining virtual run.

The full `python3 scripts/build_native_wireless.py` rebuild and final deployment
package verification passed, including ARM checks, manifest hashes, fresh
embedded helpers/wireless core, absence of a standalone receiver in unified BT,
and the current Java JAR. Bundle: `build/p5092-native-wireless`. Manual HU
validation of long playback, recovery audibility and voice latency remains.

### Wired receive-queue backpressure correction (2026-11-01)

The subsequent HU capture showed three first-lane resets and roughly 17.1 seconds
of generated gap silence, without PCM underrun. The receive queue stayed nearly
full while real-packet delivery fell to about half rate. Host reproduction
confirmed that `was_tick` read and discarded plain LPCM datagrams at full queue
capacity before releasing slots to the sink. Downstream gap padding could then
keep the queue saturated and perpetuate loss.

Plain LPCM now stops reading when its receive queue is full, retaining the next
datagram in the kernel until a later tick has space. Identity/replay validation,
queue bounds, reset ownership and the compressed receiver policy are unchanged.
A capacity regression verifies delivery without retransmission. Two twelve-minute
consuming-driver runs cover continuous and eight-packet bursts, a slow source,
and a 240-ms scheduling pause; both require zero receive queue drops and zero
invented gap-silence samples. The earlier implementation fails that assertion.
Kernel/network loss remains possible under unbounded producer backlog.

After driver preparation, START refreshes monotonic time for every lane.
`audio_start_prepared` records preparation duration once per START; the existing
playout-start line records first-PCM time and accumulation duration. The existing
periodic audio summary now includes `queue_drops` and `receive_backpressure`.
The shared startup accumulation policy is unchanged; these timestamps separate
preparation delay from accumulation in future manual HU captures.

Validation passed: `scripts/test_wireless_audio.sh` (including the continuous and
burst LPCM consuming-driver runs), `scripts/test_wired_audio.sh`,
`scripts/test_wired_iap2.sh`, `python3 tests/deploy_test.py`, Docker clang-format
16, and the full `python3 scripts/build_native_wireless.py` rebuild/package
verification. Manifest hashes, fresh embedded helpers/core and current Java JAR
were checked. Bundle: `build/p5092-native-wireless`. Audible quality and initial
startup latency still require manual HU validation.

Speech queue/recovery policy and clocked full-duplex regression coverage:
2026-11-04 P5092 speech playout.

Capture servicing delays and confirmed overruns recover within the existing lane;
unrecoverable capture still closes both directions. See
P5092 capture recovery
for bounds, RTP continuation and manual HU acceptance.

## Buffered AAC stereo (type103)

The wireless media lane also supports TCP/APAP AAC-LC 48-kHz stereo through
`buffered_session.c`. It owns a bounded 5-MB receive ring, validated MPEG-4
cookies, the existing FDK decoder and the existing PCM output adapter. It starts
at a negotiated NTP/monotonic anchor and handles rate, flush and cookie commands
through WAI v13 generation-bound IPC. Type102 and type103 share the MEDIA lane.
See the protocol, bounds and validation report.

## Concurrent roles (2026-11-22)

The service has eight bounded instance slots shared by USB and WLAN, rather
than one speech decoder/capture object for all type100 roles. Each slot owns its
Opus decoder, speech playout, capture state, sockets and generation. The sole
AAC-media route remains shared by type102/103. WAI v13 configuration carries
the protocol stream type independently of its storage index. Extra UDP tuples
42114–42123 are included in the complete reviewed WLAN and wired PF policies.
See the common role-instance contract.

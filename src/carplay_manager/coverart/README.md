# Shared CarPlay cover art

Wired and wireless parent adapters own incoming artwork and publish it through the shared
[DSICarplay provider](../dsicarplay/README.md). Java receives stock `updateCoverArtUrl(ResourceLocator,
validity)` and feeds the current BAP picture provider. The resource path remains
the same; the legacy native CPHB transport and hook artwork/RGD publishers are retired.

| Source | Responsibility |
| --- | --- |
| `coverart_transfer.*` | Bounded, ordered iAP2 file-session payload reassembly |
| `jpeg_safety.*`, `coverart_image.h` | Bounded EXIF inspection and named image fields |
| `carplay_coverart.*` | Image worker, contain resize, PNG encoding, checked PNG replacement and DSI notification |

The network adapter advertises a file session alongside control when the artwork
consumer is installed, using locally allocated ID11 when the peer has not yet
sent SYN. Incoming session IDs come from the validated peer SYN descriptor,
not an assumed fixed ID. A single negotiated file session is supported. Link
checksum, global sequence, duplicate detection and ACK stay in `iap2_core`.
File bytes never enter control-message storage. Identify and MFi authentication
must succeed before the adapter forwards image payloads; finish stops forwarding.

Setup accepts an 8-byte BE size (zero means unknown) or an optional BE artwork
kind. Data completion uses First/Last opcodes rather than JPEG SOI/EOI searches.
Image signatures must occur at file offset zero. Unknown/non-image files and
malformed/oversized transfers are discarded without failing CarPlay. Incoming
Cancel/Success/Failure retire transfers. The active receiver sends Start after
accepted Setup and Success immediately after complete validated image reception,
before waking the decode/publication worker, matching xcertplay/diplay completion
ordering. Rejected transfers receive Cancel. Decode/write/rename failures and
coalescing after Success are local outcomes; they never send a second response
for an acknowledged transfer. The datagram opcodes are defined in Apple Accessory
Interface Specification R32, section 54.3.3, pages 366–371
([source](https://www.scribd.com/document/863231068/Accessory-Interface-Specification-R32-No-Watermark)).
The old upstream hook was a passive tap; its host process sent these replies.
The receiver now queues replies under the image worker mutex and sends them on
the existing network iAP2 event-loop channel, with its shared sequence and ACK
policy. Reset clears queued replies. The image worker never sends protocol replies,
and a stale worker cannot publish an image from an ended session. The reply queue
is bounded to 32 entries.

Bounded diagnostics record negotiated file session, received/dropped file
packet counts, metadata tag26 presence and transfer rejection reasons. No track
text or image bytes are logged. Tag26 in StartNowPlayingUpdates matches R32
table 95-109 (the much older R2 used tag20; this implementation targets R32).

Policy bounds: four concurrent files, 800000 compressed bytes each, 4096 pixels
per dimension and 8 Mi pixels before decoding. A single worker coalesces pending
complete images. `stb_image` v2.30 moved unchanged to `third_party/stb/`, without
TLS, stdio or unrelated codecs. JPEG and PNG become 256x256 RGB PNG with black
aspect-ratio padding. Normal top-to-bottom orientation is retained; EXIF vertical
flip is corrected, other EXIF rotations retain the old implementation's behavior.

The existing firmware cache directory `/var/app/icab/tmp` must be writable.
The 2026-10-12 native-SI readback confirmed that the old ICAB directory
`/var/app/icab/tmp/37` was absent; the receiver had disabled artwork at startup.
The Java lifecycle now explicitly subscribes to `DSICarplay.ATTR_COVERARTURL`
on each service attachment: the saved stock safe proxy's notification list
contains attributes 3, 4, 5, 7, 8, 9, 10 and 12, but omits cover art (6).
No directory creation or partition remount occurs. Missing directory disables
artwork with a diagnostic; file-operation failure leaves control/audio running.
Per the user's 2026-10-12 instruction, publication follows the old hook's
ping-pong symlink scheme, in the existing ICAB directory:

1. Write and close the inactive `coverart_0.png` or `coverart_1.png` slot.
2. Create a process-specific temporary symlink with a relative slot target.
3. Rename that symlink over `/var/app/icab/tmp/coverart.png`.
4. Remove the previous slot, then publish the canonical URL through DSI.

No `/37` directory is created. Reset during writing discards the inactive file
without swapping the symlink. On process restart the retained symlink determines
the active slot, so the worker writes the other one. Success acknowledges
reception before conversion or file operations; symlink/rename failure preserves
the old cover and is logged locally. Java
uses the ResourceLocator URL, with no fixed filename fallback. Symlink/rename
support in this ICAB directory still requires the next manual HU run.

The earlier `/tmp` candidate completed three incoming JPEGs (125761, 199570 and
57295 bytes), but every rename within `/tmp` failed with EXDEV (errno18), matching
`docs/cluster/p5092-airplay-live.md`. This evidence is specific to `/tmp`; it does
not establish whether rename works in the ICAB cache. The requested ICAB symlink swap is tested locally; it has not yet been confirmed on HU.

Session reset cancels partial/pending transfers, clears deduplication and
withdraws artwork from the DSI cache for the originating authenticated epoch.
An in-flight decode can finish but cannot commit after its generation is reset.
Identical artwork is published again in a new session. Graceful TEARDOWN resets
immediately; other releases reset during session cleanup. Shutdown waits at most
1000 ms for the image worker before retaining its isolated storage until process
exit; its stopping flag prevents any further DSI access. Receiver logging starts before
workers and drains after shutdown. Published logs contain metadata, never images.

## DSI publication

Artwork uses attribute6 and the existing COMM worker, per-client confirmation,
revision cache and one-second dispatch/allocation retry. Only an open matching
application epoch may update or withdraw the cache. Session end clears the state;
a late subscription receives current cache. Null ResourceLocator/invalid2 withdraws
artwork, and confirmation adds the existing 0x80 flag. CRC bits, including zero
and negative signed picture IDs, are preserved. No additional socket or worker
is created for publication. The decode worker copies metadata into the DSI model;
it never calls external COMM methods.

Saved P5092 evidence: reply vtable `0x12488` slot9 -> `0x1052c`, packet21.
The job at `0xb4cc` calls ResourceLocator serializer `0x3810`, which reads
int32 ID+0 and URL SharedPtr+4; native size is 0x10. The stock Java reply
service independently dispatches packet21 to `updateCoverArtUrl`, and its
ResourceLocator serializer reads ID then optional URL. QNX asserts the layout;
`inspect_p5092_phone_updates.py` pins ELF hashes and relevant instructions.

Java `CoverArt` is a DSI-fed cache/callback model. Invalid/null/empty resources
clear it; the BAP dispatcher updates the current station and retires old picture
re-request mappings on withdrawal/source change. `CarPlayApp` no longer starts
the Java CPHB server or legacy RGD module. Historical Java helpers/prototypes can
remain as source, but they are not the artwork transport or an active RGD module.

Legacy hook RGD publication and CPHB zoom/night consumers are removed rather
than retained as dead listeners. USB AltScreen SETUP/TEARDOWN, video-service owner,
view and IDR behavior remain. The optional Recents hook retains metadata-only
native diagnostics; its CPHB bridge is retired. This change does not add a new
wireless RGD or map zoom/night implementation. RGI Start/Stop and receive
capabilities are removed from the generated profile, and StartRouteGuidanceUpdates
is absent from the four-entry bootstrap subscription table until a separate MR. Rebuild both the Java patch and
full wireless bundle (the BT hook embeds the receiver) before manual installation.

## Upstream comparison

Reviewed upstream commit
[`a35cf3744a1fa7489ecb0debb4d6043bf0c2569d`](https://github.com/luka-dev/mib2q-carplay-rgi-next/tree/a35cf3744a1fa7489ecb0debb4d6043bf0c2569d/hook/coverart)
on 2026-10-12. Adapted LuKa's `coverart_stream.c` ordered file payload layer and
`jpeg_safety.*`: size-only Setup, PNG, explicit completion, bounded active files,
newer-transfer ordering, EXIF offset-overflow checks and predecode pixel bounds.
The passive raw-link scanner/reorder queue was not copied: the receiver already
owns authenticated type130 delivery and must ACK/validate through its existing
link core. Legacy conversion/contain behavior and the unchanged stb vendor bytes
come from this repository; no runtime Cinemo or libc interposition remains.

## Validation

- `sh scripts/test_wireless_coverart.sh`: ASan/UBSan literal file and link vectors,
  real PNG conversion/checked rename and publication, deterministic reset during write and
  identical-image new-session notification.
- `sh scripts/test_iap2_network_session.sh`: existing v1/v2 network tests and ten
  independent literal Bluetooth/network wire vectors (network RGI disabled).
- `sh scripts/test_iap2_phone.sh`: music/phone/artwork mock COMM, owned values,
  slot9 dispatch, retries, signed/zero IDs, late subscription and withdrawal.
- `sh scripts/test_carplay_phone_java.sh`: actual DSI listener and artwork cache
  against the saved firmware JAR; compile with Java 1.4 and verify bytecode.
- `sh scripts/build_wireless_receiver_host.sh` and
  `sh scripts/build_wireless_receiver.sh`: host and QNX ARMv7 builds.
- `bash scripts/test_airplay_alt.sh`, `python3 tests/deploy_test.py`, and
  `bash scripts/build_hook.sh`: legacy hook/video/deployment regression checks.

These are local checks. Manual MHI2Q/P5092 acceptance remains: negotiated file
session and status behavior on a real iPhone, writable image directory, first
cover, rapid skips, JPEG/PNG orientation, DSI re-subscription, disconnect/reconnect
with identical artwork, cluster re-requests and uninterrupted audio/input.
The agent does not connect to the head unit.

## Shared USB use (2026-10-30)

This directory is owned by the manager and serves both transports. The source
API is now `carplay_coverart_*`; the implementation and output contract are
unchanged. There is no additional executable or deployment profile. The wired
parent application adapter forwards authenticated, negotiated USB file-session
payloads, drains replies through the USB link owner and scopes publications to
its native epoch. See the wired application contract.

## Early wired transfer scheduling (2026-10-31)

The wired capture starts two file transfers while the four startup subscriptions
are still being acknowledged. Start/Success replies now take priority over the
remaining subscriptions after the current transport transaction completes. A PTY
USB regression injects Setup immediately after StartNowPlayingUpdates and checks
Start arrives before the remaining subscriptions finish, then verifies Success
and PNG publication. Wireless scheduling is unchanged.

The supplied wired transfer ends with an empty Single packet; no valid image
reaches decoding/publication. This capture does not establish the cause of the
empty transfer or prove the scheduling change fixes physical artwork. Diagnostics
now include the Setup-declared size and bytes accumulated before each transfer
outcome, without image data or track text. Empty files remain excluded from image
publication. See capture evidence.

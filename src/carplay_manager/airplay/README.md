# Shared AirPlay library

Transport-independent AirPlay code used by the wired and wireless adapters.
It is compiled into the caller from `sources.list`; there is no new runtime
library, executable, installer profile or firmware configuration.

| Files | Responsibility |
| --- | --- |
| `http.*` | Bounded incremental HTTP/RTSP parser (including `X-Apple-StreamID`) and response status definitions; `ap_http_*` |
| `playback.h` | Playback V2 (CarPlay video) wire names: feature, `/info` keys, `/command` envelope and player message types |
| `plist.*` | Binary plist validation, reading and bounded writing; generic `bp_*` API |
| `setup.*` | Pure typed stream descriptors, field presence/kinds, one audioType classifier and explicit PCM-role mapping; `ap_setup_*` |
| `control_records.*` | ChaCha20-Poly1305 control record framing and counter/key lifetime; `ap_record_*` |
| `clock.*` | Monotonic/NTP conversion, timestamp encoding and clock filtering; `airplay_clock_*` |
| [`stream.h`](../../common/airplay/stream.h) | Shared stream type and type130 client identifiers |
| [`pairing/`](pairing/README.md) | SRP, pair-setup/verify, TLV8 and identity/trusted-peer persistence |

The wired adapter uses HTTP/plist for SAP/SETUP and live /info, plus clock/timing definitions.
Its capability profile, USB interface and discovery policy remain in `usb/airplay/`.
Shared platform DNS-SD mechanisms live in [`../dnssd/`](../dnssd/README.md),
outside this protocol library. The wireless
adapter additionally uses pairing and encrypted control records. Library placement
does not enable those extra exchanges on wired sessions. Generic crypto stays
in `src/common/crypto/`; iAP2, MFi helpers and media-service IPC keep their own ownership.

This library may depend on common code and vendored dependencies, never on an
application or its native firmware provider. It does not include `struct receiver`,
choose a network interface, own UDP/TCP sockets, launch media or register COMM
services. Adapters retain transport-specific state and I/O. The wireless timing
adapter retains its peer port and polling deadline; the wired server retains its
IPv6/USB listener and uses the same NTP conversion and timestamp encoder.

Public APIs are transport-neutral, with no compatibility headers or aliases in
`carplay_manager/wlan/`. Build manifests record the shared source list and
all current library sources/headers.

Run `sh scripts/test_airplay.sh` for independent literal HTTP/plist/NTP/control
record vectors and compiler-derived dependency boundary checks. The latter cover
transitive includes, refusing application dependencies in the library and wireless
dependencies in wired sources. Run `scripts/test_wired_sap_session.sh` for actual
wired loopback SAP/control/timing and `scripts/test_wireless_receiver.sh` for the
wireless protocol/media suite. These are host checks; HU validation is manual.

## Verification of the extraction (2026-10-27)

The full ten-stage project rebuild and final sixteen-artifact native-SI package
checks pass, including current shared-library source provenance, embedded helpers
and Java JAR checks. Independent literal HTTP/plist/NTP/control-record vectors,
compiler dependency boundaries, wired SAP/control/IPv6 timing and USB bridge
checks, the standalone wired QNX link, managed receiver loopback and 44
deployment/recovery tests pass. The timing adapter regression also checks that
reinitialization clears its peer port and polling deadline.

This changes code ownership and removes wired's dependency on wireless internals.
It does not fix the manager exit/setup issue in capture `15e95143e8b36f4b` and
has no new on-unit validation.
The wireless host suite also passes: its initial run covers protocol/audio,
DNS-SD and identification cases; a stable continuation covers fixed ports,
main/cluster video, mixed streams, automatic recovery and service readiness.

## Shared SETUP descriptors (2026-11-07)

`setup.*` parses a bounded streams array without allocating resources, reserving
IDs, logging, owning sockets or retaining receiver state. Descriptors borrow
string bytes from the input view. Fixed adapter tables classify permitted stream
types and selectors; malformed entries remain individually describable so USB
can reject a whole batch while WLAN keeps its accepted subset and input order.
Missing IDs, explicit zero, booleans and integer identities remain distinct.
Type130 seed and optional connection ID are parsed separately.

The single role table recognizes the existing audioType names and maps explicit
media/alert/telephony/speechRecognition selectors to PCM roles. Generic/default/
compatibility resolution still depends on transport/lane/direction and the USB
phone/speech modes. The legacy speech selector remains distinct, with no invented
PCM meaning. This extraction changes no admission policy or platform call order.
Independent literal plist vectors live in `tests/fixtures/airplay-setup.inc` and
are checked by `tests/airplay_setup_test.c` through `scripts/test_airplay.sh`.

## Stream-130 subtypes and Playback V2 (2026-12-09)

Type 130 alone names no client. `ap_setup_data_kind` classifies it by
`clientTypeUUID` (case-insensitive): the captured iAP2 tunnel, Playback V2
(`A6B27562-…`), overlay UI (`E3DC3EA6-…`), unknown, or missing. The internal
`client_uuid` field holds the wire key `clientTypeUUID`; the instance key
`clientUUID` is parsed separately as `instance_uuid`, beside the
type-preserving `sessionType`, `controlType`, `channelID`,
`wantsDedicatedSocket` and `sendMessageAsIs`. `ap_setup_playback_valid` checks
only presence and kinds (integer type 130, canonical clientUUID, integer
numbers, Boolean/integer flags): the values come from iOS 27 static RE
(mhi2-carplay-cluster) and DiPlay, not from a P5092 capture.

`ap_http_parse` records `X-Apple-StreamID` as absent, valid (bounded decimal)
or invalid (malformed or repeated). Unlike CSeq an invalid value does not
fail the message: legacy routes never read it. Vectors:
`tests/fixtures/airplay-playback.inc` (plistlib), `tests/airplay_setup_test.c`,
`tests/airplay_library_test.c`.

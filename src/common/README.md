# Shared source libraries and utilities

This directory owns reusable source libraries and cross-component utilities.
Programs and hook libraries live in sibling directories under `src/`. The
existing build scripts compile and link the required source files directly;
this organization adds no new runtime `.so` or separate `.a` build targets.

`carplay_session_descriptor.*` owns the explicit project-private SI/manager
session descriptor. Transport USB/WLAN is independent of the physical firmware
connector. The codec carries only scalars and rejects unknown/reserved fields;
actual PID/source/device admission belongs to the SI IPC adapter. It does not
serialize native pointers, C++ strings or pairing credentials.

| Directory | Responsibility |
| --- | --- |
| [`carplay_video/`](carplay_video/README.md) | Shared session intent, adapter/service owner IPC and screen protocol definitions; receive implementation belongs to `carplay_video_service` |
| [`crypto/`](crypto/README.md) | Shared crypto operations |
| [`iap2/`](iap2/README.md) | iAP2 framing/authentication state, message definitions, Bluetooth/network control codecs and shared stream key derivation |
| `mfi/` | Certificate/signature job lifecycle (`mfi_auth_job.*`), stock-library validation and helper IPC definitions; helper executables are separate |
| `wireless_audio/` | Shared UDP/APAP wire/crypto definitions, bounded AAC cookies and generation-aware receiver/service IPC; runtime sessions and PCM belong to carplay_audio_service |

Screen AEAD crypto (`screen_aead.*`) and diagnostic receive/decoder supervision
are private to [the video service](../carplay_video_service/README.md).

## Shared utilities

| Files | Responsibility |
| --- | --- |
| `utf8.h` | Bounded UTF-8 validation shared with plist and name encoders |
| `async_log.*` | Bounded per-process diagnostic queue shared by receiver, video service and decoder; writer-only sink IO |
| `cluster_surface.*` | QNX Screen/EGL surface support used by renderers and video service |
| `carplay_geometry.h`, `carplay_video_config.h` | Shared geometry and video configuration |
| `airplay/stream.h` | AirPlay stream type identifiers shared by USB and wireless session adapters |
| `carplay_control_target.h` | Token-bound selected-phone IPC shape and MAC normalization shared by Bluetooth hook and receiver |
| `wireless_file.h` | File operations shared by receiver and Bluetooth hook |

## ExitView connection model

`navigation/exit_model.*` is the port of the stock ExitView connection model
from P5092 `libPathfinderApp.so`: per-lane records (entrance lane, exit
direction, exit lane, recommendation and kind flags) for up to two linked
maneuvers, the native identifier text grammar, its validation codes, prepared
lane rows (positions, fork/merge width rules, edge-fork flags, additional
lanes) and lane-marking events. It is pure data with fixed capacities and is
shared by the manager (record building) and the renderer (geometry). Its event
style names describe the native condition that emits them; their drawing
meaning is not established.

`scripts/test_exit_model.sh` checks it against saved native results
(`tests/fixtures/exit-model-native.jsonl`) under ASan/UBSan and builds it as a
QNX ARMv7 object. The full differential run executes the native code on the
saved HUD identifier dictionary plus generated layouts and mutations:

```sh
cc -std=c99 tests/exit_model_dump.c src/common/navigation/exit_model.c -o /tmp/exit_model_dump
PYTHONPATH=build/firmware-python:build/host-python-deps \
python3 tools/firmware/compare_exit_model.py \
  local_logs/stock-rgi-20261108/files/navigation/libPathfinderApp.so \
  local_logs/stock-rgi-20261108/files/navigation/resources/app/au/eu/HUD/exitview_id_map.txt.gz \
  /tmp/exit_model_dump
```

Native code reads before its row vector when an additional lane names a
direction absent from its leg; the port refuses that input
(`CP_EXIT_MODEL_UNSUPPORTED`). The validity rules that reduce a decoded model
are the separate `navigation/exit_rules.*` port below.

`navigation/exit_records.*` ports the native record builder (`0x3FAFB8`) that
feeds the model from one junction's lane data. It has three paths:

- explicit lane connections (`NLLaneConnectionInfo`), sorted and with special
  exit lanes on the route flagged;
- a two-direction split of the entrance lanes over each direction's exit lane
  count, used when there are no usable connections;
- a straight special-lane layout from the entrance and exit lane masks.

A positive lane override is the native reduced entrance count. Results beyond
the port's fixed record capacity, or values that do not fit a byte, are
refused with `CP_EXIT_MODEL_CAPACITY`. `scripts/test_exit_model.sh` also
checks the builder against `tests/fixtures/exit-records-native.jsonl`. The full
differential run uses generated junctions:

```sh
cc -std=c99 tests/exit_records_dump.c src/common/navigation/exit_records.c \
  src/common/navigation/exit_model.c -o /tmp/exit_records_dump
PYTHONPATH=build/firmware-python:build/host-python-deps \
python3 tools/firmware/compare_exit_records.py \
  local_logs/stock-rgi-20261108/files/navigation/libPathfinderApp.so /tmp/exit_records_dump
```

`navigation/exit_rules.*` ports the native validity rules
(`MR::ExitViews::ValidityRules`, `0xA2A278`) that reduce a decoded model before
its identifier is built. Per leg, in native order:

- at most the configured number of extra branches per forking entrance lane
  and merging exit lane; without middle-lane splits, an entrance lane shared
  by adjacent directions keeps one record;
- a two-direction pair becomes the closest configured exit combination;
- exit lanes per direction and entrance lanes are trimmed from the middle,
  keeping the recommended lane; the route direction is cleared by a
  combination;
- side-road header bits, forced lanes and HOV kinds follow the rule flags.

The rule values are the saved `validityrules.xml`, embedded as
`cp_exit_rules_table`. The XML turns complete lane reduction off, so only the
general and reduced rule types are reachable. A second leg whose entrance lanes
no longer match the first leg's recommended exit lanes yields result
`CP_EXIT_RULES_LINK_MISMATCH` (11). The rules edit the legs only: the stock
code (`0x3FB670`) applies general rules, encodes the identifier
(`cp_exit_model_identifier`, native `0xA258D0`), then applies reduced rules to
the same model and encodes again. Decoding that identifier yields the prepared
rows the renderer draws.
`scripts/test_exit_model.sh` checks the port against
`tests/fixtures/exit-rules-native.jsonl` and the table against
`tests/fixtures/exit-rules-table.jsonl`. The full differential run compares
each rule type alone and the stock sequence, including the encoded
identifiers, and checks the embedded table against the XML:

```sh
cc -std=c99 tests/exit_rules_dump.c src/common/navigation/exit_rules.c \
  src/common/navigation/exit_model.c -o /tmp/exit_rules_dump
N=local_logs/stock-rgi-20261108/files/navigation
PYTHONPATH=build/firmware-python:build/host-python-deps \
python3 tools/firmware/compare_exit_rules.py $N/libPathfinderApp.so \
  $N/resources/app/au/eu/exitview/validityrules.xml \
  $N/resources/app/au/eu/HUD/exitview_id_map.txt.gz /tmp/exit_rules_dump
```

`navigation/exit_identifier.*` ports the single-maneuver construction
(`0x3FBC28`) that joins these steps: junction lane data → records → model
(header bit 7 marks records built from lane connections) → general rules →
identifier, then reduced rules on the same model → identifier. Junctions with
special lanes take native paths that are not ported and are refused with
`CP_EXIT_MODEL_UNSUPPORTED`. `scripts/test_exit_model.sh` checks the port
against `tests/fixtures/exit-identifier-native.jsonl`; the full differential
run emulates `0x3FBC28` on generated junctions:

```sh
cc -std=c99 tests/exit_identifier_dump.c src/common/navigation/exit_identifier.c \
  src/common/navigation/exit_records.c src/common/navigation/exit_rules.c \
  src/common/navigation/exit_model.c -o /tmp/exit_identifier_dump
N=local_logs/stock-rgi-20261108/files/navigation
PYTHONPATH=build/firmware-python:build/host-python-deps \
python3 tools/firmware/compare_exit_junction.py $N/libPathfinderApp.so \
  $N/resources/app/au/eu/exitview/validityrules.xml /tmp/exit_identifier_dump
```

`navigation/exit_junction.*` fills the junction lane data from a CarPlay lane
panel, in place of the map lane connections the stock navigation core
supplies. Directions use the core's 22.5-degree sectors (`0x1416F18`): an iAP2
angle `a` maps to `((a + 180) * 100 + 1125) / 2250 & 15`, so straight ahead is
8. Each lane connects to the sector of every arrow. Native lane 0 is the
rightmost lane, and exit lanes are counted per direction in that order.
Adapter policy, not stock data: the phone's recommended lanes become the forced
lanes of the route direction. `tests/exit_junction_test.c` checks sample panels
through the stock identifier construction.

Keep implementation inside its owning library. Add a utility at this level only
when multiple components need it. Both transports can share code within
[carplay_manager](../carplay_manager/README.md).

## Related programs

- [wireless_receiver](../carplay_manager/wlan/README.md): receiver loop and network request handling.
- [mfi_auth_helper](../mfi_auth_helper/README.md): stock certificate retrieval and challenge signing for Bluetooth/network iAP2 authentication.
- [mfi_sap_helper](../mfi_sap_helper/README.md): stock MFi exchange used to answer the receiver's AirPlay `/auth-setup` request.
- [mfi_sap_session_helper](../mfi_sap_session_helper/README.md): retained wired SAP Exchange/Decrypt helper, prepared offline.
- [identity_provider](../identity_provider/README.md): independent runtime P5092 identity helper.
- [identity_source_capture](../identity_source_capture/README.md), [wireless_net_observer](../wireless_net_observer/README.md): diagnostic programs.
- [hook_btstack](../hook_btstack/README.md): Bluetooth wireless preload library, started by [bt_loader_launcher](../bt_loader_launcher/README.md).

The actual video decoder is a separate executable in
[carplay_video_decoder](../carplay_video_decoder/README.md). Project-wide geometry,
Screen code and file/identity helpers live directly in this directory. Third-party crypto stays under
[third_party](../../third_party), and the Python control model/replay driver
under [tools/wireless](../../tools/wireless).

Generated fingerprints, identities, embedded helper images, private configuration
and crypto vectors remain in `build/` or temporary directories. Build scripts
supply their include paths; do not commit them into source directories.

## Verification

Run from the repository root:

```sh
bash scripts/test_wireless_bridge.sh
bash scripts/test_iap_tunnel.sh
PAIR_TEST_PYTHON=/path/to/python-with-cryptography bash scripts/test_wireless_receiver.sh
bash scripts/check_wireless_audio_qnx.sh
```

The receiver suite covers pairing, media, iAP2/MFi jobs and simulated iPhone
sessions. The bridge suite covers Bluetooth adapters, loader lifecycle and
identity source collection, using local firmware fixtures. These are host checks, including
sanitizers and loopback tests, not on-unit validation. See the
receiver boundary notes
for implementation scope.

The isolated MFi helpers share the pinned stock-library check in
`mfi/mfi_backend.c` and child IPC constants in
`mfi/mfi_helper_protocol.h`. No standalone MFi diagnostic is built.

The host/HU platform integration test lives in
[`tests/wireless_platform_test.c`](../../tests/wireless_platform_test.c); see its
[test guide](../../tests/wireless_platform_test.md) for the optional QNX build.

`wireless_audio/` owns the UDP wire/authentication/replay contract, pure APAP
parsing/cookie validation and bounded generation-aware helper IPC. The [manager](../carplay_manager/README.md) owns the
helper process through `audio_helper.*`. All audio UDP
receive/authentication and bounded scheduling execute in private `src/carplay_audio_service/audio_session.c/.h`;
its private `aac_decoder.c/.h` and `pcm_output.c/.h` own AAC decoding and
PCM/QNX driver handling. The shared codec also exposes pure wired PCM RTP
BE16-to-LE16 parsing; its IPv4/scoped-IPv6 receiver adapter reuses the private
audio service queue. Receiver control and HMI readiness stay with
`src/carplay_manager/wlan/`. Authentication does not infer PCM alignment/sample
counts for compressed bytes; driver counters count completed physical writes.
Type103 TCP reception, compressed buffering and anchor-controlled AAC stereo
playback belong to the service's private `buffered_session.c/.h`; see the
type103 implementation report.

`local_process.[ch]` binds kernel Unix socket PID/UID/GID to live process
credentials and kernel birth identity (QNX INFO, macOS libproc, Linux procfs).
Birth guards PID reuse; failures preserve output and refuse admission. It does
not inspect executable paths, argv, auxv or mapped files. Another executable
with the expected UID may connect; token/generation/ACK/lease checks remain
independent session requirements. QNX SDK-typed ARM tests permit only INFO
queries, so executable inspection cannot silently return to this path.

`carplay_bt_bootstrap.[ch]` owns the private CBT1 bootstrap frame. It transmits
exact serial/name, bootstrap token, AP address and local hardware identities;
PID/path/native pointers and pairing keys are absent. `carplay_bt_channel.[ch]`
checks kernel peer credentials/birth on both socket ends, requires explicit
server acceptance, and enforces sequence/generation and heartbeat lease. An ACK
means bootstrap accepted, never CarPlay/media readiness. Callers own fds and
thread/deadline scheduling; EOF revokes the bootstrap. Tokens are not logged.

`carplay_bootstrap_paths.*` derives the boot-local WLAN bootstrap paths used by
both the BT hook and the manager. Both pass the BT PID and connection generation,
so an SI launch retry uses the same paths within that connection. The formatter
only constructs names, including the reviewed handoff framework's JSON suffix.

`scripts/test_carplay_bt_bootstrap.sh` tests literal wire vectors, real kernel
process/socket identity, same-UID admission, ACK/heartbeat/replay/loss, and real
fcntl setters returning positive success. `check_carplay_bt_bootstrap_qnx.sh`
checks SDK compilation/link; `tools/firmware/emulate_local_process.py` runs the
SDK-typed QNX process identity oracle. These do not build an install bundle.

`carplay_session_channel` also supports CSW1 WLAN launch offers containing an
SI-attested BT owner PID/UID/GID/birth and CBT1 bootstrap. Descriptor epoch and
generation identify the BT source; the complete fixed-size offer is echoed after
parameter validation, before native services are published. Owner/process validation is an orchestrator duty. The
channel checks framing, generation, zero padding and exact ACK; legacy CSM1 stays
compatible. Independent literal-layout/fragmentation/malformed-frame tests live
in `tests/carplay_session_channel_test.c`.

CBT1 version 2 has no flags field (removed 2026-11-08). Every offer grants SI
process ownership for a generation and promises no receiver spawn by BT; it is
independent of listener/media readiness. The manager always runs the single
profile: main+cluster video, BT handoff and an unbounded service lifetime.
Version 1 frames, including their flags, are refused by version.

CBT1 LISTENING/WITHDRAWN status carries a manager PID/launch, port and public key
in a fixed 72-byte frame. Status requires an accepted offer; sequences and
launches reject stale endpoints, and withdrawal is terminal for that launch.
`carplay_session_channel` carries the same status after the full CSW1 ACK, bound
to its actual child descriptor. USB/legacy CSM1 accepts no status. Independent
literal and real parent/child socket tests cover both paths.

The BT publisher sends SI-owned offers and consumes authenticated listener status.
SI owns the unified manager; the former shadow/standalone build branches are
removed.

`carplay/` owns reusable /info construction, display/HID resources and CarPlay
mode/command codecs extracted from the wireless application for wired reuse.
It depends on common protocol code only, and owns no transport or native provider.
See [shared CarPlay descriptions](../carplay_manager/profile/README.md).

Shared AES-CTR backend: `crypto/aes.*` loads the exported P5092 crypto ABI or
uses macOS CommonCrypto for host verification. It owns no sockets or firmware
session state. `net/address.h` provides bounded IPv4/scoped IPv6 representation,
serialization and peer comparison for private media IPC.

`carplay_bus_protocol.h` defines the CPHB frame and message IDs shared by the
manager cluster channel and Java `CarplayBus`; transport and domain state stay
inside their manager components.

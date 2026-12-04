# Offline wireless tools

## Control prototype

Host Python 3, standard library only. No HU access, sockets, discovery,
Bluetooth or AirPlay implementation. This is the post-identification,
post-MFi **control core**, plus a replay driver. It is not a deployable
wireless CarPlay receiver.

Run from the repository root:

```sh
python3 tools/wireless/replay.py --demo
python3 tests/wireless_control_test.py
```

The synthetic demo asserts a fake receiver lifetime, processes fragmented
CSM input and generates `5703`, `4301`, `5703`. It also verifies that a request
before receiver readiness produces no endpoint, and that closing Bluetooth
leaves receiver lifetime intact. `sent_frames` remains zero. No real AP
credentials, keys or phone identifiers are needed.

## Protocol scope

Formats are based on the locally inspected xcertplay commit
`8885cbaac72eba1c0882b8ecc5b9a5f6c7126950`, particularly
[Iap2Messages.kt](https://github.com/shilapi/xcertplay/blob/8885cbaac72eba1c0882b8ecc5b9a5f6c7126950/shared/src/main/java/com/shilapi/xcertplay/iap2/message/Iap2Messages.kt)
and
[Iap2WirelessControlClient.kt](https://github.com/shilapi/xcertplay/blob/8885cbaac72eba1c0882b8ecc5b9a5f6c7126950/shared/src/main/java/com/shilapi/xcertplay/transport/Iap2WirelessControlClient.kt).
This is interoperability research, not an Apple protocol specification.

- `5702` generates WPA/WPA2 `5703` using TLVs 1–4. BSSID is omitted.
- `4300` generates `4301` only when its wireless group explicitly says
  available and a receiver is asserted ready. Port is **u32**, with wireless
  SSID/passphrase/channel/IP/security group and receiver identity fields.
- `4e0d` records boolean availability. Unavailability invalidates queued
  output; it does not stop the receiver or prove WLAN disconnection.
- `4e0e` validates and retains transport identifiers in memory, then allows
  a bounded post-notification `5703`. No persistence or identity correlation
  is implemented yet.
- `1d03` closes this control lifetime. Unknown messages return no output;
  an integrating adapter must dispatch them to their actual consumers.

Unlike the reference's unconditional response to `4300`, this prototype
requires explicit wireless availability. The replay policy permits five
pre-notification Wi-Fi outputs, two post-notification outputs and one start
output per control epoch. These are conservative prototype budgets, not
protocol constants. Budgets count **generated** frames, including those an
adapter later discards. Failed sends do not automatically retry.

`parameters()` is for singleton input fields in these messages. It rejects
all duplicate tags; it is not a general parser for every iAP2 group. The
outgoing `4301` codec permits repeated IP address fields as in the reference.

## Adapter contracts

1. A Bluetooth backend must expose a real iAP2 link/control session. The
   `Decoder` accepts CSM (`40 40`) only **after** link framing/reassembly,
   checksums, session routing, ACK/retransmit and flow control. It cannot
   consume raw RFCOMM (`ff 5a` link packets) directly.
2. On a new control lifetime, call `open()` and retain its epoch. The adapter
   must perform Identify, real MFi authentication and subscriptions, then
   call `authorize()` for that epoch. A raw `aa05` never opens this gate.
   Starting a new Identify/authentication attempt requires a new epoch and
   decoder; transport errors/timeouts must revoke authorization or close it.
3. Receiver integration supplies `ReceiverReady(token, Endpoint(...))` only
   after its listener, pairing identity, Bonjour/AP requirements and session
   handling are actually ready. The core does **not** verify that claim.
   A listening TCP port alone is insufficient. Endpoint public key and
   device ID must come from that receiver, not guessed constants.
4. Feed complete CSM frames to `receive(epoch, wire)`. Returned `Outbound`
   objects contain sensitive binary payloads. Recheck `can_send()` just
   before writing on the serialized adapter thread; never log `wire`.
   Receiver changes and authorization changes invalidate previous output,
   even when the same receiver token is reused after revocation.
5. `close()` invalidates control output but does not destroy the receiver.
   The independent WLAN session owner decides when to stop AirPlay.

No runtime adapter is implemented. Python is a host reference model, not
assumed available on QNX. A native port must preserve the lifecycle contracts
and pass these vectors before any HU integration.

The native wireless adapter now uses the shared loader, CM, SDP, RFCOMM and
MFi implementation. Intermediate standalone probes were retired on 2026-09-28;
use `scripts/build_wireless_bundle.sh` and `scripts/wireless_receiver_probe.py`
for the combined path. Their historical results remain in the firmware notes.

## Replay format

`python3 tools/wireless/replay.py --trace PRIVATE.jsonl` reads one
JSON object per line. Events: `open`, `authorize` (three boolean fields
`identified`, `authenticated`, `subscribed`), `receiver_ready` (`token` and
an `endpoint` dictionary matching `Endpoint`), `receiver_down`, `rx` (`hex`
CSM bytes, possibly fragmented), `close`. The `demo()` function provides a
complete synthetic example. Traces with real endpoint data are private and
must remain outside commits. Output contains only message IDs, lengths and
state; input is omitted from errors. Processing is bounded to 4096 events.
This format does not directly ingest existing HU logs or PCAPs.

## Relationship to the native runtime

This Python model deliberately stops at post-authentication control. Bluetooth
SDP/RFCOMM, iAP2 authentication, pairing and media handling are implemented in
other components; their absence here is not a list of repository-wide gaps.
The model is used by replay and regression tests, not launched on the HU.

The native implementation is under `src/`, not this directory:

| Code | Runtime role |
| --- | --- |
| [iap2_control_codec](../../src/common/iap2/iap2_control_codec.h) | Encodes Wi-Fi and CarPlay-start responses for Bluetooth/network callers |
| [iap2](../../src/common/iap2/) | Link/session state, authentication and type-130 tunnel handling |
| [airplay/pairing](../../src/carplay_manager/airplay/pairing/) | Pairing TLVs, pair-setup, pair-verify and pairing store |
| [crypto](../../src/common/crypto/) | Crypto provider, key derivation and self-tests |
| [Bluetooth hook](../../src/hook_btstack/README.md) | Stock Bluetooth SDK adapters and receiver handoff |
| [receiver](../../src/carplay_manager/wlan/README.md) | Network session, requests and child-process integration |

Wireless CSM IDs and field tags are defined in `control.py` and the native
`iap2_control_codec.h`. Wi-Fi response fields and the nested CarPlay-start
wireless group use separate namespaces even where their numeric tags match.
Keep independent literal wire vectors when changing either implementation.

Run the native adapter and Python regressions from the repository root:

```sh
sh scripts/test_wireless_bridge.sh
sh scripts/test_iap_tunnel.sh
sh scripts/test_iap2_network_session.sh
```

The first suite checks the C/Python control codecs, Bluetooth adapters and loader
behavior. The tunnel suite checks authenticated framing and key derivation with
independent host crypto vectors. The iAP2 suite checks shared session state and
MFi child lifecycle. These are host checks, not a real phone session.

For the combined experimental HU build, use `scripts/build_wireless_bundle.sh`;
installation/collection/restore are handled by `scripts/wireless_receiver_probe.py`.
The [platform probe](../../tests/wireless_platform_test.md) is a separate
synthetic target check. Historical boundaries and captures are retained in the
firmware research index.

## Receiver research executable

`receiver_main.c` is the optional diagnostic executable entry point used by
`scripts/build_wireless_receiver.sh`. It includes the manager-owned receiver
implementation to exercise its private standalone research path. The installed
native-SI package runs the receiver inside `carplay_manager`; the subsystem at
`src/carplay_manager/wlan/` has no `main` or embedding build flag.
Host executable adapters and the shared native-provider fixture live under
`tests/wireless_receiver*_harness.*`.

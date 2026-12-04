# iAP2 protocol support

Shared source library for the Bluetooth hook and network receiver. Build scripts
compile the required sources directly; this is not a separate runtime library.

| Files | Responsibility / API prefix |
| --- | --- |
| `iap2_identity.*` | Source-field encoding and transport-profile merge; `iap2_identity_*` |
| `iap2_messages.h` | Shared message IDs and protocol fields |
| `iap2_application_profile.h` | Common USB/wireless application declarations and receive-placeholder classifier; host wireless generator reads the same registry |
| `iap2_core.h` | Transport-independent link, framing and Identify/MFi state; `iap2_core_*` |
| `iap2_core_errors.h` | Internal core failures; `iap2_core_error` and `iap2_core_error_name` |
| `iap2_bt_link.h`, `iap2_bt_auth.h` | Bluetooth SDK send slots, authentication adapter and callbacks; `iap2_bt_link_*`, `iap2_bt_auth_*` |
| `iap2_carplay_control.*` | CarPlay availability, subscriptions and Wi-Fi/start response scheduling; `iap2_carplay_*` |
| `iap2_file_transfer.h` | Negotiated file-session link fields and transfer opcodes; artwork reassembly belongs to the shared manager coverart worker |
| `iap2_now_playing.*` | Nested Now Playing codecs, partial metadata/playback/position snapshots; `iap2_now_playing_*` |
| `iap2_phone.*` | Bounded Communications/Calls/Power codecs and incremental snapshots; `iap2_phone_*` |
| `iap2_vehicle.*` | VehicleStatus, requested location fields, checked NMEA and PASCD codecs; `iap2_vehicle_*`; provider/scheduler ownership stays in the manager |
| `iap2_control_codec.*` | Wi-Fi and CarPlay-start message encoding; `iap2_control_*` |
| `iap2_tunnel_rx.*` | Authenticated type-130 receive framing; `iap2_tunnel_*` |
| `iap2_tunnel_key.*` | DataStream receiver key derivation, also reused by media codecs; `iap2_tunnel_derive_read_key` |

`iap2_bt_auth.h` is an implementation fragment included by `iap2_bt_link.h`.
The Bluetooth adapter's build profiles also support isolated protocol tests;
its production caller is `src/hook_btstack/`. The network adapter lives in
[`src/carplay_manager/wlan/iap2_tunnel_session.h`](../../carplay_manager/wlan/iap2_tunnel_session.h). The core performs no I/O or allocation; callers own
serialization, clocks, callbacks and buffers.

Vehicle codecs and the explicit-engine component encoder serve both USB and
network application adapters. Acquisition, freshness, subscription scheduling and
queue admission belong to the manager. See P5092 vehicle data
for the native source contracts, fuel-search guard and manual acceptance checks.

`iap2_core_handle_control_message` dispatches complete, parser-validated CSMs.
It handles Identification/MFi and explicitly accepts Now Playing, Route
Guidance/maneuver, Power, Communications and Call State updates without changing
authentication state. Application consumers are not implemented in the core.
Unsupported network messages remain nonfatal without a lifetime quota;
unsupported Bluetooth messages during authentication retain their rejection.

Error strings retain the historical `IC_ERROR_*` spelling so existing log
analysis remains compatible. They are not wire values.

Verification: `scripts/test_wireless_bridge.sh`,
`scripts/test_iap2_network_session.sh`, `scripts/test_iap_tunnel.sh` and
`scripts/test_wireless_receiver.sh`. Adapter and codec tests compare against
independent literal wire vectors.

Adapter failures live in their owning headers and state: `iap2_bt_error` in
`iap2_bt_link.h`, `wlan_iap2_tunnel_error` in
`src/carplay_manager/wlan/iap2_tunnel_session.h`. They never
write adapter-specific codes into the core. Aggregate diagnostic helpers let
callers check either layer; terminal failures retain their first cause.

The network adapter consumes Communications, Call State and Power through
`iap2_phone.*` directly for every complete CSM. The Bluetooth/core layer does
not publish these attributes. See P5092 contracts and validation.

USB uses the same negotiated file-session framing and bounded CSM capacity; its
worker owns ACK/retry state while the parent `usb/iap2_application.*` owns application
subscriptions and native publication. See the wired application contract.

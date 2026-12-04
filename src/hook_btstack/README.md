# libbt_wireless

The sole shipping BT hook bootstraps the SI-owned unified manager. Its build
artifact is `libbt_wireless.so`; installation retains the historical
`libbt_loader_probe.so` filename for launcher/recovery compatibility. There are
no probe/auth-only, standalone receiver, shadow publication or optional unified
build branches. Video and the reviewed Bluetooth handoff helper are included.

| Source | Responsibility |
| --- | --- |
| `bt_preload.c` | Restore the preload environment, initialize async logging and arm event handling |
| `bt_phone_events.c`, `bt_phone_abi.h` | P5092 connection callback, initial reconciliation and per-connection worker |
| `bt_phone_lifecycle.c`, `bt_phone_lifecycle.h` | Serialized workers, duplicate suppression, disconnect cancellation and generations |
| `bt_sdp.c`, `bt_sdp_abi.h`, `bt_sdp_capture.h` | Targeted discovery and late-response rejection |
| `bt_rfcomm.c`, `bt_rfcomm_link_state.h` | RFCOMM, iAP2/MFi, generation storage and cleanup |
| `bt_auth_backend.h`, `bt_identity_provider.h` | Isolated MFi and identity helpers |
| `bt_iap2_identity.h`, `bt_iap2_wireless_identity.h` | Local address and wireless Identify extension |
| `bt_wireless_runtime.h`, `bt_remote_name.h` | Bootstrap resources, phone metadata and wireless control |
| `bt_bootstrap_client.c`, `bt_bootstrap_client.h` | Authenticated CBT1 SI channel and manager readiness |
| `bt_ap_address.h`, `bt_connection_progress.h` | Live AP selection and connection milestones |
| `bt_diagnostics.h` | Route retained report interfaces through `cp_log` |

The constructor starts no discovery thread. A successful connection event creates
a detached worker; duplicate connection/authentication events do not create another
worker. SDK initialization performs one reconciliation of the SDK's four permanent
remote slots. A connection arriving long after boot remains eligible. The former
90 one-second boot polls and CM-handler-list selector are removed.

The worker copies the phone address and generation, then prepares identity/AP/
helpers outside the SDK mutex. It allows 15 seconds for the selected connected
remote. It submits discovery once through the SDK API as soon as preparation
and the connected remote are ready. The native SDK serializes SDP requests;
there is no project wait for an empty queue or two-second RFCOMM stability. Disconnect cancels the generation; a
reconnection waits for cleanup and creates a new thread. SDK deinitialization or
fatal error cancels pending work. Failed thread creation leaves the connection
pending for its next successful native notification.

SDP queries, RFCOMM channels/packets and Remote Name commands retain distinct
storage so delayed native callbacks cannot overwrite a later connection. Stale
callbacks are discarded; a late successful old RFCOMM open closes only that old
channel. Storage retention is bounded to 64 workers per process; reaching the
limit logs `retention_limit` and requires restarting the project/BT process.
This is an internal memory bound, not a build or configuration option.

`scripts/prepare_bt_hook_host.py` produces a complete private copy of the pinned
stock BT executable. Only the dynamic callback symbol becomes an undefined import
resolved from the preloaded hook. The native thunk and code remain unchanged; the
hook forwards every event to that original thunk. There is no runtime text patch
or executable writable mapping. The saved complete stock file remains the recovery
source. `tools/firmware/inspect_p5092_bt_phone_events.py` executes the saved ARM
registration, forwarding thunk and remote enumerator and verifies event IDs.
It models loader symbol resolution; actual QNX loader binding needs manual HU
validation.

Authenticated bootstrap, current phone/USB serial/name association and live AP
state permit early Wi-Fi credentials. CarPlay START additionally requires the
current authenticated manager channel's listener port/key and launch generation.
An ACK alone does not indicate readiness. The worker revokes the START gate before
SDK contention and rejects stale snapshots. Manager launch replacement rearms
START; AP/channel loss withdraws readiness. Closing the BT source channel lets SI
manage its session lifetime; BT never spawns or signals a receiver/manager.

Shared transport-independent codecs belong to `src/common/iap2/`. The wireless
receiver runs inside `carplay_manager`. Only its Wi-Fi iAP2 session sends the five
navigation/media/power/communications/call subscriptions; BT handles Identify,
MFi and wireless discovery/credentials/START. No BT subscription or stop commands
are sent. The existing reviewed private handoff framework remains restricted to
`bluetooth_handoff_helper` and never overrides SI's stock COMM configuration.

Logging uses the bounded async queue initialized before callbacks, with a retained
close-on-exec descriptor for `/tmp/bt_loader_probe.log`; shutdown drains it.
Logs identify event/status, generation, waits and stale callbacks, excluding
phone addresses, credentials and protocol payloads. Historical log/session field
names remain for recovery compatibility.

Run `sh scripts/test_wireless_bridge.sh` for host regressions and
`sh scripts/check_bt_bootstrap_qnx.sh` for a component link with existing generated
inputs. A deployable result requires the complete build:
`python3 scripts/build_native_wireless.py`. Firmware fingerprints, helper images and private config are generated under `build/`. All verification
is local; build success does not establish on-unit CarPlay success.

## Rejected RFCOMM open recovery

A synchronous SDK open status 19 with no admitted/owned channel can schedule a
fresh connection worker after helper/SDP cleanup and a cancellable 1000 ms
backoff. At most three attempts belong to one connected peer; duplicate native
connection/auth events do not reset the budget. Each worker allocates fresh,
process-retained channel/query storage, rediscovers the remote slot and runs a
new SDP query. No stock channel is closed. Disconnect/shutdown cancels recovery;
admitted channels and iAP2/MFi failures are excluded. A real disconnect/reconnect
starts a new budget. Status 19 is an SDK result, not errno or proof of one specific
firmware branch. See evidence and tests.

The BT hook does not contain pairing keys or read/write the persistent receiver
identity. The SI manager loads or creates its AirPlay identity on the unit;
`identity_provider` remains the separate live firmware/iAP2 identity helper.

## Current Wi-Fi configuration

`bt_wifi_config.*` runs only on the deferred preparation worker, outside SDK
locks. Each new connection attempt reads the stock `pc s:0x01b800e1:39` password,
then `uaputl sys_config`, then the password again. The full reader executables
are fingerprinted against the reviewed P5092 app.img. No shell, writes, saved
credential fallback, framework override, or extra COMM agent is introduced.
The stock `pc` uses the existing `testclient` Agent from unchanged framework.json.

The password must remain equal across the reads. The AP must be started with
WPA2/PSK/AES-CCMP; PBKDF2-HMAC-SHA1(password, SSID, 4096, 32) must equal the
live driver PSK. Missing, masked, changed, unsupported, truncated or timed-out
inputs refuse preparation. The samples are not atomic; this does not promise
protection against arbitrary simultaneous AP reconfiguration. New attempts read
again. Both 5703 and the Identify wireless component use this one snapshot.
The existing private, generation-scoped `/tmp/wcp-iap-wifi-*` protocol record
passes it to the manager. It is not an installed firmware configuration.

`bt_wireless_config.h` no longer contains `bw_ssid`, `bw_password`, `bw_channel`,
or the SSID-bearing `bw_component`. Readers' output and credentials never enter
diagnostic logs. Logs identify the source as
`live_persistence_uap0_psk_verified`. WPA verification reuses the vendored BSD
SHA1 implementation; its full notice is packaged as `WIFI-SHA1-NOTICE`.
See P5092 source evidence.

Wi-Fi diagnostics emit fixed reason/field tokens without echoing reader output.
`wireless_wifi_query` records begin/completion, stage, utility path, failed
operation, errno, stdout byte count, duration, exit code, signal and whether the
child was reaped (including after timeout/overflow cleanup). `-1` exit code means
no normal exit was observed; signal `0` means no terminating signal was observed.
Fingerprint failures identify `pc` or `uaputl` and the open/descriptor/stat/type/
size/read/CRC operation. Snapshot failures distinguish changed password,
framing/length/text errors, missing/duplicate fields, stopped AP, unsupported
security, channel errors, malformed PSK and PSK mismatch. A PSK mismatch does not
prove whether the password or AP snapshot was stale. Parser diagnostics name
only the field, never its value. Tests inspect the actual log and reject the
synthetic SSID, passwords, driver PSK and child output if any appear in it.

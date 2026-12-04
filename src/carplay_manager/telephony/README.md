# VC telephone integration

The SI-owned manager serves the VC telephone tab for both USB and WLAN.
There is no DIO preload library or firmware `dio_manager.json` replacement.

`carplay_phone.c` owns telephone state and snapshot publication.
`phone_lists.c` owns the bounded ListUpdate assembler and the ListUpdates/call
command encoders. Protocol fields live in `src/common/iap2/telephony.h`.
Both Identify profiles advertise the same messages and both transports send
StartListUpdates after the existing five subscriptions. WLAN sends its matching
Stop; USB link closure revokes subscriptions as before.

The cluster CPHB connection (owned by [`cluster/carplay_cluster.c`](../cluster/README.md))
multiplexes route guidance, full recents/favorites and communications/power
snapshots. Its three latest snapshots replay on reconnect and SYNC_REQ. There
is one connection, so telephony cannot preempt the route-guidance client in Java.
Commands are bounded, expire after one second, and are discarded at session
reset or bus loss. Session boundaries also close the socket generation, including
a partially received command, and Java discards queued writes for that connection. The transport admits them only in its current authenticated
application session and sends them through its existing serialized iAP2 queue.
Queue acceptance is not a phone-side action acknowledgement.

Lists validate whole messages before mutation, including nested TLVs, duplicate
fields/indices, UTF-8, sizes and timestamps. Count starts a fresh indexed
snapshot; continuations fill its missing rows. Incomplete or unavailable lists
publish empty, preventing reuse of stale dial targets. Only cellular-service
entries are exported: numeric FaceTime IDs cannot become `tel:` numbers.
The superseded standalone Java history receiver/probe and their bytecode patchers
are removed. The shipping path retains the draft safeguards against ambiguous
name-only dial selection and noncellular IDs, and has no separate probe, opt-in
flag, IPC token or disk cache. Independent stock BAP/FastList conversion and
managed-list lifecycle tests remain in the active phone Java suite.

Java `telephony/GatedPhoneService`, `GatedPhoneListener`, `GatedAddressBook` and
`ServiceManagerPhone` adapt upstream luka-dev/mib2q-carplay-rgi at
`91e301dfed64bdb1982c036fcf7f0eb568f0bc8a` (LuKa, GPL-3.0).
The wire builders follow its car-tested ListUpdates and call-control layouts;
manager ownership, validation, transport queues and CPHB implementation are local.
The Java gate uses stock FsgSetup's CarPlay verdict (connection type 5), exposes
the normal telephone tab (type 3), and replays cached stock values on gate-off.
Calls come from the existing manager DSI provider. The Cinemo orphan-call filter
and speculative one-second hangup eviction are deliberately omitted: only real
DSI snapshots remove calls. Tel-wheel HID duplicates are suppressed while the
BAP gate owns a call. Dialing uses the stock `tel:` UI route; a bounded pending
URL survives the MMI foreground transition.
The shared native DSI provider handles requestUI2's URL through the USB/WLAN
AirPlay command queue; write completion does not acknowledge a phone-side call.

Recents use explicit UTC seconds and the HU display offset, with a UTC Calendar.
Mic mute follows accepted local commands, as upstream; changes made on the
phone during a call are not read back by the current subscription.
The HU phone-app disclaimer state machines are unchanged.

Verification:

- `scripts/test_phone_cluster.sh`: independent literal wire bytes, split/shrunk
  lists, malformed input, FaceTime exclusion, real CPHB framing/expiry and positive
  QNX fcntl setter success after real descriptor operations.
- `scripts/test_carplay_phone_java.sh`: saved P5092 interfaces and mock BAP;
  gate/stock restoration, calls, failed command isolation, lists, missed calls,
  signal and dial routing, plus existing DSI callback checks.
- Existing USB PTY, network iAP2, wireless receiver, Java and deployment suites.

All evidence here is local. VC call presentation/actions, list ordering/time,
background dialing, phone-side mute and reconnect behavior require manual HU
validation. No head-unit connection is performed by the agent.

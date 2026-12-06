# Cluster publications

`carplay_cluster` composes the navigation and phone publishers for one USB or
WLAN application session. It owns one CPHB connection to the Java process and
coordinates begin/reset/stop, sticky replay, navigation ticking and authenticated
phone-command admission. It contains no iAP2 list parsing or RGD state logic.

`cluster_bus` owns CPHB framing, nonblocking sockets, per-message sticky snapshots
(RGI text, phone lists, phone state and the binary guidance scene, replayed in
that order), the non-sticky guidance liveness signal, SYNC replay and the
bounded CMD_TEL wire queue. Session reset closes the socket
generation, discarding incomplete frames and queued commands. Its wire constants
live in `src/common/carplay_bus_protocol.h` and mirror Java `CarplayBus`.

The sibling domain components remain independent:

- `route_guidance/carplay_rgd` owns RGD state and publishes RGI text, the
  binary guidance scene and its liveness signal through an injected callback. It includes no cluster bus, phone state or telephony header.
- `telephony/carplay_phone` owns list assembly and phone/power text publication;
  `phone_lists` owns the list/command codec. It does not include RGD headers.

The iAP2 router has separate admitted route-guidance and phone-list sinks. USB
and WLAN pass them to this coordinator without routing ListUpdate through RGD.

`test_route_guidance.sh` links the navigation owner in an executable with no bus
or telephony sources, then checks the bus separately. `test_phone_cluster.sh`
checks the bus/list codec and `test_wired_iap2.sh` exercises the complete composed
owner over real host sockets/PTYs. WLAN/network tests cover its other adapter.
All verification is local; HU/VC behavior still requires manual validation.

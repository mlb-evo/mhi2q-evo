# Route guidance

CarPlay route guidance for both transports in `carplay_manager`. The phone's
iAP2 route guidance is published to Java over the CPHB localhost bus. Java
`RouteGuidance`/`BAPBridge` (ported from upstream luka-dev/mib2q-carplay-rgi)
drive BAP (Navigation LSG 0x32) for the HUD and the cluster text, and feed the
[maneuver renderer](../../maneuver_render/README.md) for the cluster arrow: the
AU491 FPK cluster draws no BAP maneuver arrow itself.

| Source | Responsibility |
| --- | --- |
| `rgd_tlv.*` | Bounded decoders for 0x5201 RouteGuidanceUpdate, 0x5202 ManeuverUpdate and 0x5204 LaneGuidanceInformation |
| `rgd_state.*` | Upstream hook contract: `route_generation`, reserved maneuver slots (`mN_full`), lane events keyed by their own index (`lgN_lane_complete`, passed events dropped), `route_state=0` reroute debounce and complete `key:type:value` snapshots |
| `carplay_rgd.*` | Navigation-only owner; injected text publisher supplied by the cluster coordinator |

Protocol tags live in `src/common/iap2/route_guidance.h`. Decoders reject a
whole message on any framing error. Key names, slot policy and debounce follow
the upstream routeguidance hook (2026-11-06), which the ported Java consumer
expects; the dio_manager hook itself is not used.

## Wire contract

- Identify adds RouteGuidanceDisplayComponent `0x001e` (86 bytes, component
  `0x0010`, nine MHI3-ordered fields) to the common application components,
  in both the USB C profile and the wireless Python profile. The stock P5092
  Identify has no such component, so stock CarPlay never receives route
  guidance.
- `StartRouteGuidanceUpdates` (0x5200) is the fifth shared subscription. It
  carries the component ID and presence requests for source name,
  source-supports-RG and exit info. The wireless teardown sends
  `StopRouteGuidanceUpdates` with the component ID. USB teardown keeps its
  existing policy: only StopNowPlaying is sent, and closing the link revokes
  the rest.
- 0x5201/0x5202/0x5204 are consumed after Identify and authentication. They
  are no longer receive-only placeholders.

## Lifecycle

The transport-scoped cluster coordinator owns the RGD instance. The USB
application owns that coordinator per authenticated session; the WLAN receiver
owns one for its lifetime and clears it at every session
begin, teardown and release. A clear publishes `route_state=0`,
`maneuver_count=0` and a `disconnect_reason`, so Java tears its BAP state
down. The shared [cluster coordinator](../cluster/README.md) owns CPHB and composes this
navigation owner with the independent telephone publisher. RGD has no bus or
telephony dependencies.
The newest route snapshot is sticky: Java receives it on (re)connect and
after `CMD_SYNC_REQ`. A queue that stalls past `CLUSTER_BUS_QUEUE_BYTES` drops
the link instead of buffering history. Each snapshot is complete, so the
next connect replays the current state.

## Tests and open hardware checks

`scripts/test_route_guidance.sh` checks literal decoder vectors, slot and
lane remapping, the debounce, the hard clear and CPHB sticky/sync replay over
a real socket. Wire changes are covered by the iAP2 identity,
subscription, network-session, wired and wireless receiver suites.

Still unvalidated on the HU:

- iOS accepts the component and starts 0x5201 on both transports.
- Renderer geometry over the CarPlay cluster video (ctx 80) and over the stock
  map (ctx 82).
- The retired hook retried 0x5200 when the phone was restoring an active
  Maps route. The manager sends it once per session. If guidance is missing
  after reconnecting mid-route, add the retry.

## Owned navigation evidence

USB and WLAN now attach the provider's numeric RMC fix and original acquisition
times to full RGD snapshots. Java forwards an independent owned snapshot to the
renderer; only explicit phone distance/angles qualify as matching evidence.
Position never refreshes the distance time or bypasses route-zero debounce.
See numeric fix and input transport.

## Current road and arrival time

The native snapshot already carries `current_road`, `eta_seconds` (absolute,
64-bit) and `time_remaining_seconds`. Java sends the current road to BAP
CurrentPositionInfo (19), independently of next-road/signpost TurnToInfo (20),
and arrival time to TimeToDestination (22). The info toggle temporarily replaces
only the current-road line with the trip summary. See
the BAP field mapping and host checks.

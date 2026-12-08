# Native navigation decisions

The manager owns PSF opening/querying, current-road classification, matching the
phone's current maneuver against the map, and retaining the confirmed junction
until its semantic owner changes. `guidance.c` runs on the cluster transport
loop and uses `stock_psf_provider.c` for asynchronous, bounded acquisition.
No database I/O or decompression runs on the transport loop.

Only the current advertised CarPlay list entry is authoritative. Its native
slot version and route generation are the same owners exported to Java. Map
matching uses original position/distance sample times and explicit phone angle
presence. Matching never substitutes a nearby unrelated intersection. A
confirmed junction survives GPS loss and distance updates; a changed phone
geometry/type/driving side, route end, rerouting or a new maneuver releases it.

`carplay_rgd.c` publishes the scene as its own binary CPHB frame,
`EVT_GUIDANCE_SCENE` (0x0021): a u32 sequence followed by the complete scene. It
is sticky, follows the RGI text that produced it and is sent only when its bytes
change. An unchanged active scene is confirmed once per second by the 4-byte
`EVT_GUIDANCE_ALIVE` (0x0022) signal carrying the same sequence; Java keeps a
scene live for 3 s after its frame or matching signal. Liveness is independent
of GPS freshness and does not renew evidence timestamps. An unencodable scene is
published as withdrawn and never blocks the RGI text. All geometry and its owner
are serialized together by `src/common/navigation/scene_decision.c`; both
instrument-cluster drawing and HUD descriptor conversion consume this decision.
Java is the existing BAP and renderer transport adapter.

Semantic header types live in `src/common/navigation/`. Compatibility includes
under `src/maneuver_render/` remain for local research fixtures. The PSF reader,
matching implementation and acquisition worker belong only to this component.

## ExitView on P5092

The manager builds the stock general and reduced ExitView layout identifiers
from the resolved lane panel (`exit_junction.c`, then the ported construction
in `exit_identifier.c`), as the stock ExitView receives them from navigation.
The scene (version 8) carries both, each uppercase ASCII in a 244-byte
zero-padded field. The ExitView is offered only when the general identifier
is built: the renderer lays out the whole view from it with the ported stock
generator (`src/maneuver_render/README.md`), and the scene decoders (C and
Java) reject an ExitView without it.

The lane arrows are the ExitView evidence, whatever the maneuver type: a shown,
complete lane panel whose recommended lane continues in the route direction
admits the view when the stock model builds its identifier. Ordinary turns
with lane arrows therefore show ExitView too. The view stays in KDK when the
model rejects the panel (for example a single lane), when a phone side road
has no lane arrow, when a confirmed map junction has more roads than the
arrows, for straight ahead over straight-only lanes, and for lane statuses
other than possible and recommended. A lane highlighted with the unavailable
angle keeps its listed arrows. The phone draws lane arrows at coarse angles
while the exit angle is the road's own: when every recommended lane highlights
the same arrow on the exit angle's side, that arrow gives the route direction,
and a phone side road counts as covered when it falls in the stock direction
sector (22.5 degrees) of one of the arrows. The `guidance: selection` log line records the
maneuver type, the lane panel
(`panel=showing/complete:position:status:primary/angles`) and the stage where
admission stopped (`exit-stage=`), with the phone's exit angle and the route angle used
(`exit-angle=`, `exit-route=`).

A complete phone lane panel takes priority. When the iPhone supplies no panel,
the manager can use verified PSF lane connections for supported dedicated or
shared-lane two-lane splits. An explicit hide request takes precedence.

Host checks include `scripts/test_guidance_scene.sh` and
`scripts/test_stock_psf_lane_split.sh /path/to/BalticStates_Basic.psf`.
The latter uses a separately supplied P470 map. It replays both route choices
through map matching, lane splits, lane resolution and scene transport,
including four measured three-lane forks with controlled phone lane plans.
On-unit validation is pending.

## Automatic PSF map selection

The worker catalogs compatible regional Basic files under the stock navigation
roots. It reads schema and road indexes, keeping bounded envelopes of master
record coverage in memory. Road geometry is decoded on demand. A small cache
retains recent readers and query areas. World cartographic layers are excluded.

Each covering map is matched independently against the position, course and
CarPlay maneuver. A unique matching region provides the scene. When maps tie,
the manager declines map assistance for that lookup. A current-road style also
requires an independent unique road match. The manager preserves each already
confirmed scene for its owning maneuver. Map graphs and IDs stay file-local, so
a maneuver that requires combining two files uses the existing fallback.

Run `python3 tests/stock_psf_regions_test.py /path/to/BalticStates_Basic.psf`
for the regional selection regression. It partitions a saved P470 index into
two synthetic regions and checks switching, no coverage, incompatible files,
and overlap. Cold-catalog timing and switching on independently released
regional files still require validation on saved data or a manual P5092 run.

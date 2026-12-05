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

The manager publishes the iPhone's ordered lanes and recommendation mask
together with the matched junction's entrance, selected exit and road axes.
The renderer checks branch bearings and lane counts against the resolved lane
plan and fits the approach and both branches in one frame from the PSF axes.
This supports two-lane forks, including one shared lane, and dedicated
three-lane forks with two lanes continuing straight and one leading to either
a left or a right exit. The three-lane view requires a complete iPhone plan
with a single branch per lane. Blue marks the iPhone's recommended lanes,
and gray marks the other possible arrows. If the geometry cannot be combined
with the lane plan, the renderer uses the existing schematic ExitView.

With the ExitView selected, the scene (version 7) also carries the stock
general and reduced layout identifiers. They are built in the manager from
the same lane panel (`exit_junction.c`, then the ported construction in
`exit_identifier.c`), as the stock ExitView receives them from navigation. Each
is uppercase ASCII in a 244-byte zero-padded field and is empty when the
stock model rejects the panel, for example a single lane. The renderer
still draws from the lane fan fields until it lays out roads from the model.

A complete phone lane panel takes priority. When the iPhone supplies no panel,
the manager can use verified PSF lane connections for supported dedicated or
shared-lane two-lane splits. An explicit hide request takes precedence.

Host checks include `scripts/test_guidance_scene.sh` and
`scripts/test_stock_psf_lane_split.sh /path/to/BalticStates_Basic.psf /path/to/saved/exitview`.
The latter uses a separately supplied P470 map and the saved P5092
`exitviewconfig_210x153.evx`. It replays both route choices through lane
resolution, scene transport and mesh creation, including four measured
three-lane forks with controlled phone lane plans. On-unit validation is pending.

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

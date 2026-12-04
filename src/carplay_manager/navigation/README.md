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

`carplay_rgd.c` appends one complete `guidance_scene` to the normal complete RGI
snapshot. The one-second manager publication heartbeat is independent of GPS
freshness and does not renew evidence timestamps. All geometry and its owner
are serialized together by `src/common/navigation/scene_decision.c`; both
instrument-cluster drawing and HUD descriptor conversion consume this decision.
Java is the existing BAP and renderer transport adapter.

Semantic header types live in `src/common/navigation/`. Compatibility includes
under `src/maneuver_render/` remain for local research fixtures. The PSF reader,
matching implementation and acquisition worker belong only to this component.

## ExitView on P5092

The manager uses a complete phone lane panel when available. It can also use
validated lane connections from compatible Basic PSF for a matched junction with
two dedicated lanes or a two-lane continuation with one shared outer lane and
a single-lane exit. For a shared lane, it checks the destination masks and
ordered lane positions on both branches. The phone's route determines which
lanes are recommended, and an explicit panel-hide request takes precedence.
Other layouts use the existing phone or KDK presentation.

Host checks include `scripts/test_guidance_scene.sh` and
`scripts/test_stock_psf_lane_split.sh /path/to/BalticStates_Basic.psf`. The latter
uses a separately supplied P470 map. On-unit validation is pending.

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

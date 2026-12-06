# Host maneuver tools

These programs run locally for saved-firmware comparisons and visual review.
They are not deployed, linked into the production renderer, or used to connect
to the head unit. Production scene preparation lives in
`src/maneuver_render/scene/` and uses C99; the independent lane panel lives in
`src/maneuver_render/lane_panel.c`.

## Current renderer checks and previews

- `live_animation_receiver.cpp/.hpp` captures actual production scene/animation
  output for `tests/stock_live_animation_test.cpp`.
- `preview_stock_live_animation.py` turns that replay into the offline viewer.
  Run `sh scripts/test_stock_live_animation.sh` to regenerate it.
- `preview_stock_live_geometry.cpp` captures the actual production geometry and
  compares camera views. Run `sh scripts/test_stock_live_geometry.sh`.
- `preview_exit_road_scene.py` with `export_exit_road_scene.c` rasterizes the
  production ExitView scene of stock layout identifiers in software, with the
  original textures and a stand-in for the original shading.
- `verify_stock_runtime_resources.py` checks embedded original resource identity.
- `verify_stock_arrow_color.py` compares original XML/native color binding.

C++ here supplies host containers and output helpers. Production scene objects
are compiled separately as C before linking them to the host C++ receivers.
These receivers do not supply production geometry or animation algorithms.

## Independent saved-firmware comparisons

`verify_stock_*.py` compares C behavior with local saved-ARM emulation or reviewed
original resource bytes. Its corresponding `build_stock_*.c` / `inspect_stock_*.c`
is a small input/output adapter, not another renderer. The checks cover resource
parsing, road and arrow kernels, crossings and curves, fixed/animated camera,
path trimming, materials, vertex/lighting inputs, MVP and visibility.

The Python verifiers explicitly compile their C adapters, so those small
programs remain needed even though the production renderer does not use them.
Saved proprietary firmware, raw captures and generated artifacts stay outside Git.

## Standalone research previews

`research/stock_scene.c`, `stock_scene_prepare.c` and `stock_road.c` (with their
headers) assemble a fixed frame with original material programs. They retain
an independent GL-state/material check in `tests/stock_scene_test.c`, run by
`sh scripts/test_stock_material.sh`. `preview_stock_scene.c` is their macOS GL
viewer. These adapters were moved out of production `src/` to make ownership
explicit. The production material passes remain in `src/maneuver_render/`.

`preview_native_kdk.c` displays recovered OBJ geometry with diagnostic lighting;
`preview_stock_guidance.py` / `preview_stock_bitmap.c` inspect original bitmap
composition; `preview_kdk_arrow.c` displays the earlier proportion experiment.
`mesh_preview.c/.h` supplies the diagnostic GL viewer shared by geometry
previews. These have distinct documented research purposes and are retained;
the earlier proportion experiment is not a production resource implementation.
See `src/maneuver_render/README.md` and `docs/re/firmware/` for reproduction
commands and the limits of each comparison.

`verify_stock_camera_fit.py` / `build_stock_camera_fit.c` compare the bounded
native scale-search branch with `research/stock_camera_scale_fit.c`. The latter
reads boundary/range/default values from XML; it is not linked into production
and does not replace native point extraction. The explicit-anchor helper is
separately reconstructed in `research/stock_camera_anchor.c`. The fixed
camera verifier separately exercises recovered absolute projection scaling.
See `docs/re/firmware/p5092-kdk-camera-fitting.md` for exact scope and commands.

`verify_stock_camera_anchor.py` / `build_stock_camera_anchor.c` compare native
anchor-position construction with XML camera/position inputs. The joint
`verify_stock_camera_anchor_fit.py` / `build_stock_camera_anchor_fit.c` checks
search, positioning, final camera and restart. Their ARM oracles execute the
actual viewport/inverse-plane refresh; a separate native parser-descriptor probe
pins the XML field locations. All remain host research without a live classifier.

`verify_stock_camera_selection.py` / `build_stock_camera_area.c` validate
navigation-area corner construction and bounded native caller/profile selection.
The C function shares `research/stock_camera_anchor.c`; no additional renderer
is introduced. Synthetic area/type/flag data do not constitute a PSF decoder
or a mapping of native type codes to CarPlay icons.

`preview_psf_junction.py JUNCTION_JSON RESOURCE_DIRECTORY PATHFINDER OUTPUT`
feeds the GPS query's actual road axes into the existing C road/camera kernels
and compares every triangle with original KDK. It exports an unlit XML-colored
perspective view, using each approach’s verified PSF road class and a documented host crop.
Widths and colors come from its original XML style; unknown classes stop the preview.
Lane count and Z remain explicit preview inputs.
The resource directory contains original `kdk.xml`; no live map provider or
route/arrow choice is installed. See GPS query.

`match_psf_maneuver.py AREA_JSON SNAPSHOT_JSON OUTPUT` runs the strict C matcher
on a normalized phone/fix snapshot. A unique compatible match exports a junction
for the preview; every decline retains CarPlay and removes an earlier map export.
The preview orients a matched incoming road toward the camera. This is a host
replay, not a live source or shipping scene switch. See
CarPlay-first matching.

`verify_psf_map_match.py AREA_JSON OUTPUT` repeats the twelve controlled scenarios
on the documented real Baltic query area and retains exact inputs/results. These
use synthetic phone/fix evidence, not a captured route or a field accuracy test.

# maneuver_render

GLES2 cluster maneuver renderer for CarPlay route guidance. It draws the
maneuver/KDK panel into its own managed QNX Screen window, displayable **98**,
which the cluster composes in ctx 80 (over the CarPlay video 3 / background 99)
or ctx 82 (over the stock map 33). See `java_patch/.../DisplayManagerMIB2High.java`.

Sources follow upstream
[luka-dev/mib2q-carplay-rgi](https://github.com/luka-dev/mib2q-carplay-rgi)
`maneuver_render` (2026-11-01: roundabout layout, U-turn elevation, contact
shadow, transition caching, stock HUD lane panel). Local differences:

- diagnostics go through `src/common/async_log.h` (`cp_log_printf`); the logger
  starts first in `main` and is drained at exit and before the watchdog `_exit`;
  the signal handler does not log;
- the process is launched and supervised by our
  [`carplay_video_service`](../carplay_video_service/README.md), not by the
  upstream `carplay_processes.sh`/dio_manager startup.

## Data path

`carplay_manager` route guidance → CPHB → Java `RouteGuidance`/`BAPBridge` →
`RendererServer` (TCP 127.0.0.1:19800, protocol in `protocol.h`, mirrored in
`RendererServer.java`) → this renderer. The renderer is the TCP client and
reconnects on its own; it stays transparent until the first maneuver. Java
switches the cluster to ctx 80/82 only after the renderer reports a drawn frame.

## Runtime files

- `/mnt/persist/var/app/luka_carplay_maneuver/` — GL program-binary cache
  (`src/common/gl_program_cache.h`); a missing or stale entry is rebuilt.
- `/tmp/maneuver_render.log` — stdout/stderr, opened by the video service.

## Build and preview

```sh
bash scripts/build_renderers.sh          # QNX ARMv7 -> build/maneuver_render
make -C src/maneuver_render run          # macOS preview, GLFW under /opt/homebrew
```

All production renderer sources, including `scene/` and `lane_panel.c`, use C99.
Host preview/test receivers may use C++; they are not installed or linked into
the renderer. Host checks do not replace HU validation.

## KDK proportion prototype

The intended implementation uses original stock resources in our renderer;
this shape experiment does not satisfy or replace that goal. See the
named stock resource inventory
for byte-exact PNG extraction and XML/EVX reference resolution.

`kdk_arrow.c` is a pure, bounded mesh builder using the reviewed P5092 KDK
shaft/head/height/bevel proportions. It consumes a densified centerline and emits
a closed solid into `route_mesh_t`, with normals and traversal-distance tags.
It removes redundant straight samples, rejects intersecting contours and extends
the final tangent with a head. Its upper chamfer is our construction; the exact
native contour remains unknown. It is not wired into the shipping renderer,
scene compiler, animation or camera pipeline.

```sh
sh scripts/test_kdk_arrow.sh
```

This runs host geometry checks with AddressSanitizer/UndefinedBehaviorSanitizer.
On macOS it also builds `tools/maneuver/preview_kdk_arrow.c` with system CGL and
ImageIO, without GLFW, and writes ten PNGs to `build/kdk-arrow/`: straight,
left/right 90-degree, right 135-degree and U-turn fixtures at 328×181 and 210×153.
These are synthetic centerlines, not decoded CarPlay captures or map junctions.
The preview uses real OpenGL geometry with fourfold supersampling per axis,
then reduces to the panel size. Lighting, vertical-FOV interpretation, fitting
and the plain road strip are host preview choices, not recovered stock behavior.
There is no head-unit access or deployment step.

Reviewed examples: [328×181](../../assets/kdk-prototype/right-90-328x181.png),
[210×153](../../assets/kdk-prototype/right-90-210x153.png).
See stock style evidence.

## Original stock bitmap pass

`stock_bitmap.c` is a GLES2 pixel compositor for original stock artwork. It
uploads decoded straight-alpha RGBA8 pixels and draws them at native size,
using a top-left pixel origin and a component clip rectangle. It has no 3D
camera, lighting, resizing or recoloring. PNG decoding and XML interpretation
stay outside the GL component. Uploads happen before painting; drawing uses an
existing VBO. `begin`/`end` own a separate GL pass, so the following renderer
pass must rebind its state. Free images/pass while their GL context is current.

The host adapter decodes the original PNG files with the existing vendored stb
decoder. The preview planner reads the actual default XML, resolves maneuver
bitmap names, checks exported payload hashes and uses the component position,
center anchor and clip rectangle. It honors background/foreground bitmap order.
For odd sprite dimensions it uses integer center anchoring; native rounding has
not yet been confirmed. A separate destination fixture adds the explicit middle
bargraph frame in XML drawing order; it does not infer a distance-to-frame rule.

```sh
python3 tools/maneuver/preview_stock_guidance.py \
  local_logs/stock-rgi-20261108/files/navigation \
  local_logs/stock-guidance-named-20261111-verified \
  local_logs/stock-bitmap-preview-new
python3 -m unittest discover -s tests -p 'stock_*test.py'
```

On macOS this compiles the shared GLES2 component under ASan/UBSan and renders
14 original-resource scenes through CGL: six maneuver images plus destination
with bargraph, each at 328×181 and 210×153. Every output pixel is checked against
an independent CPU source-over composition on opaque black (one-channel-unit
tolerance); the verified P5092 run had zero error. `scenes.json` records the
source resource/XML SHA-256 values, positions, clips and outputs. Resources,
generated previews and binaries stay local and ignored.

The core component also compiles with the QNX ARMv7 toolchain without emutls or
C++ dependencies. This is an object-level compatibility check, not a complete
deployment build or HU validation. The live renderer build, CarPlay selection,
crop ownership and transition engine are not yet connected to this pass.

## Native procedural geometry reference

The priority is now procedural KDK. The saved ARM builder has been executed on
synthetic axes and its final triangle positions/normals/indices exported without
using our earlier approximate extrusion. See the
native geometry evidence
for seven checked cases and reproduction. `tools/maneuver/preview_native_kdk.c`
shows those OBJ meshes with diagnostic host lighting; the original ColorSpecular
binary and uniform table have been decoded and the CPU bindings checked; GPU
execution is not verified and this viewer still uses diagnostic lighting. See
material evidence. Road
geometry now has full native intersection references; preparation of the route axis before ArrowMesh remains to be restored.
Neither the firmware library nor these fixture meshes are selected by the live
renderer or packaged for installation.

## Original resource input

`stock_resources.c/h` is the renderer-side, read-only input layer for original
P5092 resources. `stock_resource_png.c` decodes original PNG into top-to-bottom,
straight-alpha RGBA8 compatible with `cr_stock_bitmap_upload`. Both modules and
the bitmap pass are included in the renderer build source lists. They do not
select a new live scene or replace the existing scene compiler yet.

`cr_stock_kdk_load(root, &doc)` reads the complete original `kdk.xml` from a
prepared bundle. The restricted ExitViewConfig parser retains all active typed
settings, skips XML comments and rejects duplicates, unsupported tags/structures,
external entities, invalid numbers and truncated input. Query entries with
`cr_stock_kdk_find`; missing entries return NULL. There are no built-in style
values. The geometry consumer must require the correct type/count for each field
it uses. XYZ positions remain in the stock Z-up coordinate system.

`stock_exit_road.c/h` draws stock ExitView road strips into the stock mesh
slots, as the P5092 scene builder does: road and HOV lanes, between, ramp and
kind 10 markings, lane transitions and borders. `cr_stock_exit_road_axes` builds
the axis collections of an identifier model (prefix, then one branch per
direction; for a linked maneuver, two exits in succession, the first leg's
route direction becomes the second leg's entrance, followed by the second
leg's branches); `cr_stock_exit_road_collection` turns each collection into
strips with the edge offset and band vector of its rows and boundary events;
`cr_stock_exit_road_markings` draws the ramp and triangle event markings,
`cr_stock_exit_road_arrows` collects the 3D arrow bodies and tips of the
recommended (or, when present, forced) rows, `cr_stock_exit_road_center`
gives each stage's camera centre and `cr_stock_exit_road_camera_center` the
still camera's offset.
Repeating textures continue along the prefix and then along each branch from the
prefix end; the second leg continues from the end of its entrance. Each leg
draws its event markings along its own entrance. The first leg's arrow into a
linked maneuver ends at the prefix without a head: native builds it with the
3D flag clear (EAA070, `cr_stock_arrow_shaft_from_parameters`), an open
beveled shaft with the 3D rear closure, and the second leg's arrow continues
from there. `scripts/test_stock_exit_road.sh` checks the collections, strips
and every slot of 129 identifiers, including 90-degree turns and 32 linked
maneuvers, against the stock build chain
(`tools/firmware/emulate_p5092_exit_model_scene.py`), together with the arrow
bodies, stage centres and the native still camera.

The renderer draws ExitView only through this path. `render_exitview` takes the
general identifier of the scene decision and `stock_exit_road_scene.c/h` builds
the complete scene from it: model, axes, strips, slot meshes, markings, 3D
arrows in `RecommendedArrowFillColor` and the still camera. The stock ExitView
is a still image: its build task (137DE6C) evaluates the camera tracks armed by
136FF64 once, at t = 0, which is the configured `CameraPosition`/`CameraTarget`
moved along x to the entrance centre, or to the mean of the entrance and
outgoing centres when these lie more than the lane pitch apart. The tracks'
later points (side-road offset) and the second track pair are not used by this
build. Meshes are
drawn in the stock order (road, HOV, transitions, border, between, kind 10,
ramp and triangle markings) with the texture each stock material selects; the
embedded profile hides ground, guard rails and lane highlights. The empty
`RoadTexture` means `RoadColor` 0x222222, which `ramp_210x153.png` repeats
throughout, so the road uses that texture. The join of prefix and branch may
come back a few binary32 ulps apart; the arrow body drops such duplicates
before the shared ArrowMesh compiler. A body that folds back inside a sharp
bend, such as the innermost of four lanes into direction 2, builds no arrow
mesh, and the whole scene is refused. `python3 tools/maneuver/preview_exit_road_scene.py
[identifier ...]` rasterizes production scenes on the host into
`build/exit-road-preview/`; the original shaders do not run there, so its
shading is a stand-in.

`cr_stock_resource_read` returns unchanged owned bytes for material, PVR, SFC or
other assets. Names are ASCII case-insensitive and accept stock backslashes;
unsafe relative paths fail. `cr_stock_resource_png` additionally checks the PNG
signature and bounded dimensions, then returns decoded RGBA. Free outputs before
reuse and use `cr_stock_blob_free`, `cr_stock_image_free`, `cr_stock_kdk_free` for
ownership. File reads/decoding belong before painting, not in the frame loop.
PNG decoding runs on one preload thread with the existing project's bounded
non-TLS stb configuration.

The host preparation step validates original CFF v2/v3 members, extracts named
payloads without conversion and copies the complete KDX, including its comments.
The native process reads the prepared files; it does not unpack CFF on startup.
PVR, SFC and the original encoded ColorSpecular material remain opaque data here;
this layer does not claim GPU/material/model compatibility.

```sh
python3 tools/firmware/prepare_stock_kdk_resources.py \
  local_logs/stock-rgi-20261108/files/navigation \
  local_logs/stock-kdk-resources-NEW
sh scripts/test_stock_resources.sh
python3 tools/maneuver/verify_stock_resources.py \
  local_logs/stock-kdk-resources-NEW local_logs/stock-kdk-resource-check-NEW
```

The verified P5092 bundle has 902 original resources and 65 active KDX entries.
The C loader's complete typed output is compared with independent ElementTree
parsing; representative PNG/PVR/SFC/material reads are compared byte-for-byte.
Host tests use ASan/UBSan and a literal translucent PNG pixel. QNX ARMv7 object
compilation passed without emutls/TLS dependencies. This is component verification,
not a complete deployment-package build or on-unit validation. No firmware assets
or prepared bundles are committed or installed by these commands. See
resource input evidence.

## Resource-driven C road geometry

`stock_kdk_crossing.c` prepares the central contour, class and per-side cuts
from raw road axes/classes and the loaded original KDX. `stock_kdk_geometry.c/h`
then builds sampled planar side paths, trims them and emits colored triangles
for asphalt, border bands and the central fan. Widths and colors come from typed
XML entries; there is no fallback style or native-library dependency.

The preparation API supports 2/3/4 sampled planar approaches starting at the
local origin in stock Z-up units, with the original lane-count policy disabled
and without lane-direction/continuation hints. Negative cuts extend sides as
in the native mixed-width Y. `stock_kdk_offset.c` now also supports sampled
planar curves with local turns <=45 degrees, through `cr_stock_kdk_road_mesh`.
Two-road corners are joined as straight axes; no smoothing radius is inferred. Sharp offset recovery,
roundabouts, camera fitting and GPU materials remain outside the road component.
The original-profile arrow builder is described below.
CarPlay/live scene selection is not connected yet. No new runtime mode/flag
was introduced.

```sh
sh scripts/test_stock_kdk_geometry.sh
PYTHONPATH=local_logs/stock-rgi-20261108/python \
python3 tools/maneuver/verify_stock_kdk_crossing.py \
  local_logs/stock-rgi-20261108/files/navigation/libPathfinderApp.so \
  local_logs/stock-kdk-resources-20261112 \
  local_logs/stock-kdk-crossing-port-NEW
```

The ASan/UBSan adapter receives no native contours or cuts. Twenty-one crossing
scenes match the saved ARM reference: ordered central contours, selected class,
cut fractions and colored oriented triangles, including degenerate faces. Coordinates are
compared at four decimals and cuts within 1e-6; colors match exactly. Native
batch merging/index layout is not reproduced. The C modules compile as QNX
ARMv7 objects without TLS or C++ dependencies. See
C geometry evidence and
C Crossing evidence.

The curved-road comparison executes native offsets and the complete cached-road
builder with separate border bands on eight scenes (left/right turns, classes,
reversed/rotated axes and an S-curve). Our C receives sampled axes plus XML;
all side coordinates and colored oriented triangles match within 1e-4. It does
not infer stock curve samples. Curved approaches are now also joined through
the common Crossing API; nine complete curved junctions match central contours,
cuts, all trimmed side arrays and colored oriented triangles within 1e-4
(coordinates) and 1e-6 (cuts).
See turns and curves for commands,
precision details and the supported local-miter subset.

```sh
PYTHONPATH=local_logs/stock-rgi-20261108/python \
python3 tools/maneuver/verify_stock_kdk_curved_intersections.py \
  local_logs/stock-rgi-20261108/files/navigation/libPathfinderApp.so \
  local_logs/stock-kdk-resources-20261112 \
  local_logs/stock-kdk-curved-junctions-NEW
```

`cr_stock_kdk_road_t.axis` and each prepared approach contain the whole sampled
path. Cuts refer to each complete offset side, with backward extension of its
first segment allowed. Multiple distinct intersections require native topology
recovery and are rejected. See
complete curved junctions.

## Original-profile 3D route arrow

`stock_kdk_arrow.c/h` takes selected entrance/exit paths plus loaded KDX and
builds the body axis, separate tip and full original-profile 3D mesh: upper
face, walls, bevel and rear closure, including normals. No native mesh/contour
is supplied to C, and no prototype style constants are used. The lower face
remains open as in the stock mesh. CarPlay/live scene selection is not wired.

Nine native comparisons cover straight, mirrored turns, fork selection and
curved routes. All ordered vertices/normals and non-top oriented triangles
match within 1e-4. Six scenes also match every oriented triangle; three allow
only alternate diagonals on the identical flat +Z upper face, with boundary,
area, winding and count checked separately. This distinction is recorded in
verification.json. The supported subset is planar zero-level, scale=1, local
shaft turns <=90 degrees, without progress/elevation hints, and requires a
final straight exit longer than head length plus shaft width.

Run `sh scripts/test_stock_kdk_geometry.sh` for the sanitizer tests and see
route arrow evidence for native
commands, the preserved normal-writing quirk and preview generation.


## Fixed XML camera

`stock_kdk_camera.c/h` reads the original camera position/target, vertical FOV
and near/far planes. It produces column-major view, projection and combined
matrices for GLES, plus the full inverse-transpose view mat4 for identity-model normals. The caller
supplies world up; planar previews use `(0,0,1)`. `CameraScale=1` is required.
This is the fixed XML pose, before maneuver fitting, rotation/translation,
alternative camera selection and street-width scaling. The live perspective
camera now uses this fixed pose through `cr_stock_kdk_camera_pose`, retaining
presentation pan/yaw/dolly. The flat camera, 2D/3D blend and view-selector
commands are removed; perspective is the sole live view.

Run `sh scripts/test_stock_kdk_camera.sh` for sanitizer checks. Five independent
saved-ARM comparisons cover two landscape aspects, portrait, off-center camera
and target, different up vectors, FOVs and clipping planes. All matrix elements
agree within 1e-4; observed maximum error including the full normal mat4 is below 1.6e-5. See
fixed camera evidence for the
reproduction command and an unlit perspective preview. ColorSpecular binary
execution and final GPU pixels remain unverified.


## Original ColorSpecular binary loader

`stock_material.c/h` reads the encoded original material from
`materials/ColorSpecular.mtlbin`, retaining its binary format and decoding the
uniform table/program bytes. `cr_stock_specular_prepare` implements the native
uniform arithmetic with explicit properties, input matrices and BGR mesh color;
it supplies no lighting defaults or world-to-properties transform.

`stock_specular.c/h` loads these bytes through a context-owner-supplied program
binary function. It requires an advertised format, successful link and typed
locations for eight material uniforms plus the separate framework u_mvpMatrix.
Apply binds the program and uploads all nine values. No
GLSL fallback is compiled. The later vertex-input layer adds attribute binding and arrow drawing; context
resolution and live CarPlay integration remain outside this pass and are not wired.
The caller must initialize the process async logger and own all subsequent GL
buffer/attribute, depth, viewport and blend state.

`sh scripts/test_stock_material.sh` runs CPU and GL receiver mock checks under
ASan/UBSan. The full original material also matches saved-ARM/Python decoding
byte-for-byte, and all uniform arithmetic matches saved ARM on synthetic inputs.
See material loader evidence.
Actual driver acceptance and rendered pixels remain unverified.


## Fixed-scene lighting and arrow vertex inputs

`cr_stock_specular_properties_from_kdk` uses the original XML light and recovered
P5092 optional defaults: specular direction (-1,0.9,-1), ambient 0.4, specular 1,
shininess 8. Explicit stock XML fields override them; malformed values fail.
The fixed native initializer copies these directions into properties unchanged.
Animated light interpolation is not covered.

The normal matrix contract is corrected to a full mat4, matching native
`0x137ed68`; the earlier nine-value synthetic receiver did not prove its size.
The loader now checks active uniform types/count and resolves original
`a_position`/`a_normal` locations. `cr_stock_specular_draw_arrow` consumes our
existing arrow's float3 position/normal client arrays and ushort triangle indices,
with bounds/finiteness checks and attribute cleanup on failure. Caller owns
viewport, depth/blend/cull state; buffers are left zero and this program bound.
No live scene calls the new pass yet. The framework MVP binding has since been restored; general animated scene
transforms and real driver acceptance remain outside the fixed-scene pass.

See lighting and vertex input evidence
for native defaults, three XML comparisons, declaration/name-parser oracles,
normal-matrix correction and the GL mock's scope. No GPU image claim is made.


## Original framework MVP

`cr_stock_specular_prepare` now takes explicit `model_view[16]`, `normal[16]`,
`mvp[16]` inputs. The original material table remains eight names; native
RenderSystem supplies `u_mvpMatrix` separately. Our pass expects nine typed
active uniforms and uploads this matrix with count=1, transpose=false.
For the supported fixed camera and identity model, pass `camera.view`,
`camera.normal`, `camera.view_projection`; do not substitute MVP for modelView.

Original TransformBase setters and NEON multiplication establish P*(V*M).
The native GL receiver observes the actual u_mvpMatrix name, layout and arguments;
three complete C XML/resource frames match within 1e-4, with observed maximum
MVP error below 1e-5. A noncommuting literal matrix fixture checks order
independently. See framework MVP evidence
for commands, addresses, layout and fixture scope. Actual GPU binary execution,
full scene composition and live rendering remain unverified/unconnected.


## Fixed scene with original road and arrow programs

`tools/maneuver/research/stock_scene_prepare.c` builds one fixed CPU frame from the loaded XML, sampled
road axes/classes and selected entrance/exit: Crossing, road/border triangles,
3D arrow, fixed camera and both lighting inputs. It supports the existing planar
profile with `FadeEdges=1`, `DrawGround=0`, `CameraScale=1`; native animated fade
controller and live CarPlay adaptation are not implemented.

`stock_program.c/h` owns shared strict binary-format/link/reflection checks.
`tools/maneuver/research/stock_road.c/h` uploads the original ColorFadeoutLighting program, its five
material uniforms plus framework MVP, float3 positions and constant +Z normals.
Adjacent triangles with equal XML colors share a draw call. `stock_specular`
continues to use the original ColorSpecular program for the arrow.

`tools/maneuver/research/stock_scene.c/h` creates/destroys both programs and draws the complete road and
border mesh before the arrow. It owns the explicitly documented fixed GL states;
the caller owns the current target, its clear, swap and subsequent state. The
scene is not wired into the running CarPlay renderer yet. Both creation and draw
require the current GL context on the owning thread and an initialized logger.

The integration test covers real CPU scene preparation, both binary interfaces,
shared MVP, colors, batching, draw order, program cleanup and GL failures. The
new macOS `tools/maneuver/preview_stock_scene.c` attempts real binary execution;
it writes a PNG only after a successful original-program draw/readback. Local
Apple M5 Pro GL 2.1 rejects the binary-format query, so no GPU image was produced.
See scene evidence and reproduction.


## Production replacement with original P5092 materials

The working `render.c` now uses `stock_runtime.c` for all 3D lighting. The previous
source lighting shader and its material presets are removed. ColorSpecular draws
existing extruded triangle streams; TextureFadeoutLightingBlendingAlphawrite
lights the existing pavement mask. The TCP/Java contract, all maneuver families,
current/next transition engine, layout, arrival artwork, lane panel and postprocess
remain connected to the same entry points. There is one supported implementation.
Original-program startup failure stops renderer initialization.

The complete unchanged KDK XML and both encoded materials are embedded from the
hash-pinned saved navigation files by `embed_stock_renderer_resources.py`.
Generated bytes live in `build/stock-rgi-resources/`; installation still replaces
one `maneuver_render` file and needs no additional resource-directory target.
The full bundle verifier checks the presence of each complete original payload
inside the packaged executable, as well as normal artifact hashes.

Live road and arrow geometry now uses recovered KDK kernels through
`stock_road_geometry.c` and `stock_route_geometry.c`. The old family road mesh
builders and prism extrusion are removed. Roundabouts and U-turns also use the recovered profile. Arrival uses original
BitmapStacker PNGs instead of procedural road/marker geometry. Near-return turns preserve a minimum
radius instead of producing a sharp reversal. Original XML supplies dimensions,
colors, light and fog. Unverified schematic roads use the urban presentation
policy. An independently matched current PSF road supplies its class for an
unbranched straight diagram; fully matched PSF junctions retain per-axis classes.

The perspective camera now uses the original XML eye, target, FOV and clipping
planes. The ordinary camera handoff now uses recovered temporal eye/target
interpolation, including native radius correction and XML AnimationTime. The old
route follower, spring and quadratic settle are removed. CarPlay supplies
schematic endpoint poses; dolly and popup offset remain. There is one
perspective view, with no flat-camera selector or projection blend.
The unit bridge is XML HeadLength / 0.182; Y-up coordinates and normals are
converted to stock Z-up. See the checkpoint document for native-comparison
results and the limits of local verification.

Road opacity is baked into a private mask before the stock texture program,
including two-scene crossfades and CLEAR/reveal. Progress still uses the existing
state/timing; its color is now supplied per triangle (resting white to XML arrow
blue), because ColorSpecular has one uniform color per draw. This can change
spatial smoothness compared with the previous fragment interpolation. Actual
original-program alpha/fog/appearance and performance still require HU validation.
No successful original-binary image on the local Apple GL driver is claimed.

Run `sh scripts/test_stock_live_geometry.sh` for sanitizer checks of all maneuver
families, clipped/chained meshes, independent current/next scenes and the CPU
camera comparison at `build/stock-runtime/live-camera-comparison.svg`.
`sh scripts/test_stock_runtime.sh` checks original-data GL receivers and matrix
conversion; `sh scripts/test_stock_material.sh` checks program failures.
Use `python3 scripts/build_native_wireless.py` for the complete deployable build.
See runtime replacement evidence.


## Live animation replay and original arrivals

`sh scripts/test_stock_live_animation.sh` executes the production maneuver
animation with CPU draw receivers at 30/20 fps and writes an offline viewer to
`build/stock-animation/replay.html`. It covers 31,298 frames / 337 handoffs,
including all family pairs, source-distance windows, original arrival side selection,
bitmap-to-KDK distance continuity, static-arrival idle behavior and clearing. The continuous
story can be paused, scrubbed or navigated by stage. The camera transition uses recovered two-camera temporal interpolation and XML
AnimationTime. Reveal opacity uses the recovered GuidanceView evaluator and
original 300 ms XML duration; the unused route-growth intro is removed.
CLEAR still hides immediately. Arrow color is the original XML blue; project
fill smoothing, white-to-blue front and blink glow are removed. Java bargraph
blink and exact-distance EatUp are retained. Arrow windows retain project adaptation. Arrival uses original bitmaps. See arrow color evidence. Arrow handoffs share the recovered camera clock
and XML AnimationTime; old frame-speed and curvature slowdown are removed. See
handoff clock evidence and
visibility evidence.
The replay does not run the main TCP queue. See
camera animation evidence.

`render_load_stock_arrivals` loads the complete original center/left/right
BitmapStacker PNGs with their original default GuidanceView XML layout. Arrival
draws one 210x153 image containing the road, platform and flag, at native pixel
size. The project terminal disk/morph, projected pole and separate flag texture
are removed. Mixed transitions blend whole scenes on the shared clock; their
mode-switch scheduling remains a CarPlay adaptation. See
arrival evidence.

The viewer projects actual emitted geometry with flat colors and approximate
opacity; original GPU shading, shadows, lane panel and postprocessing are not
shown. The original arrival artwork is included. The complete package rebuild
remains deferred by user instruction; no head-unit connection is performed.

Camera-view cleanup retains the 48-byte transport layout: former maneuver
payload byte 43 is reserved and stays zero, and command 0x04 / flag bit 0x01
are retired without renumbering progress fields. Run
`sh scripts/test_renderer_packet_java.sh` for Java 1.4 wire fixtures. Offscreen
road masks still use orthographic coordinates internally; this is a composition
step, not another camera view.

Unused legacy rectangle/triangle/arc/ring primitives, two debug border entry
points, the framing getter and dead private maneuver macros are removed. Line
and disc primitives remain used by route debugging. `stock_scene.c`,
`stock_scene_prepare.c` and `stock_road.c` are standalone research/test adapters
under `tools/maneuver/research/`; their tests and preview remain. They are not
production sources. The active retained scene compiler is `scene/scene.c`.

The visible arrow window now uses recovered P5092 prefix/suffix clipping in
`stock_path_trim.c`, verified against 224 saved-ARM fixtures. XY determines
distance; Z can carry interpolated source-distance metadata before the sweep.
The previous custom window-endpoint calculation is removed. Run
`sh scripts/test_stock_path_trim.sh`; see
EatUp evidence and input limits.
This does not replace appearance speed or progress color timing. Native EatUp
uses a matched road index/fraction. The renderer now receives exact CarPlay
remaining metres and the existing approach span, with paired maneuver/distance
snapshots. A documented adaptation maps them to the entry axis, preserving one
XML head-length and the junction anchor after framing. It does not reproduce
PSF matching. Current/next/pending distances follow engine ownership; the
bargraph level no longer substitutes for geometric position. Run
`sh scripts/test_distance_guidance.sh` and `sh scripts/test_renderer_packet_java.sh`.

## Lighting and composition cleanup

The original XML diffuse direction and recovered fixed specular defaults feed
both native materials; camera motion changes the model/normal matrices. The
unused project light-settle state and setter are removed: no shader consumed
them, but they kept requesting frames after transitions. The replay now records
31,298 frames rather than 36,893, with the same 337 handoffs.

The unused route-mask command and planar-shadow shader branch are removed.
Three framebuffer allocations remain: current roads, next roads and the private
opacity-copy target. The old `FBO_ROUTE` name actually identified next roads.
`sh scripts/test_renderer_composition.sh` executes the production composition
code with GL receivers and checks both banks at alpha 0/0.5/1, no texture
feedback, restored supersample viewport, source-over alpha and copy failure.
It does not execute a GPU shader or compare pixels. `test_stock_runtime.sh`
also verifies fixed light vectors under camera rotation.

The project lower-face contact shadow is now removed. A local saved-ARM probe
executes the KDK dispatcher, 3D-arrow submission and material selector: 40 cases
show identical submissions with ArrowShadow off/on, no reads of that setting,
and one original ColorSpecular arrow object for valid paths. This establishes
the recovered arrow path, not every possible renderer-wide shadow mechanism.
See shadow and KDK arrow evidence.
Original arrival PNGs already contain their artwork and receive no 3D lighting.

## Source ownership

- `scene/scene.c`: current/next scene ownership, cached preparation and road-command replay.
- `scene/geometry.c`: procedural road/arrow preparation using recovered C kernels.
- `scene/layout.c`: CPU bounds and framing.
- `scene/scene_internal.h`: private C structures and helpers; no public C++ types.
- `lane_panel.c`: independent screen-space lane guidance, drawing and framing.
- `stock_runtime.c`, `stock_texture.c`, `stock_specular.c`: production original-material passes.

`tools/maneuver/` contains host-only verification and previews, described in its
[README](../../tools/maneuver/README.md). Its research scene is a standalone
material experiment, not another production renderer. `stock_texture.h` includes
the actual program interface directly, with no research-road dependency.

The C migration preserves all 31,298 replay frames byte-for-byte against the
previous C++ implementation. Lane receiver output also matches exactly across
133,647 vertices (hash `e97237f07e65a9ad`), including compound glyphs, unknown
angles, ordering, overflow, both widths and interrupted fades. Run
`sh scripts/test_lane_panel.sh` for public lane API and drawing checks. Five
changed production modules also pass QNX C object compilation; no installation
package is generated by these checks.

The recovered arrow material now supplies all 3D arrow shading without a project
contact overlay. `contact_shadow.h`, its clipping/hash scratch, cached contact
vertices and custom shader/program are removed. Each `route_mesh_t` loses
36,872 bytes of contact data; the 7,200-vertex primary capacity is unchanged.
Road/arrow geometry, normals, coverage, original resource bytes, camera and
transition clocks are unchanged. The CPU replay is byte-identical; it never
rendered that contact overlay, so this is not a GPU appearance comparison.

## Native camera fitting research

The C camera now supports the recovered absolute projection scale carried by
its XML/active pose. Seven native comparisons cover nonunit scales as well as
fixed/asymmetric matrices. Original XML still selects scale one; the working
scene framing policy has not switched.

The bounded native scale search is reconstructed separately under
`tools/maneuver/research/stock_camera_scale_fit.c`, with 80 saved-ARM cases from
complete XML fixtures, including changed polygons/ranges and viewport size.
It is excluded from production: native point selection and XML profile selection
remain unresolved. Explicit-anchor positioning now has 60 native comparisons,
and the joint search/position branch has 108 more, including behind-point restart;
these remain host research until caller point/profile selection is recovered. See
camera fitting evidence.

The caller/area probe now verifies 24 native area-corner cases and 24 bounded
profile-selection cases. In the tested ordinary branch, Simple uses XML
SingleManeuverPosition; Complex fits four transformed maneuver-area corners
with its own boundary/position/range. The area is navigation data, not arrow
mesh importance vertices. CarPlay needs an explicitly documented area/class
adaptation before production framing can switch. No live behavior changes in
this caller/area increment.

## CarPlay-first map matching kernel

`map_match.{h,c}` provides a stateless, allocation-free geometric acceptance
check for future PSF scenes. It never changes the phone maneuver: no unique match
means CarPlay geometry, with cleared map IDs. It is currently used only by the
sanitized host replay/tests, not a shipping source/scene provider. Do not confuse
this kernel with a live PSF loader or numeric vehicle fix provider. See
matching contract and evidence.

`nav_snapshot.h` now receives timestamped numeric fix and raw CarPlay geometry via
the existing Java TCP connection. Input is checked against the rendered maneuver
owner and expires on the native clock. It now feeds the CarPlay-first PSF
provider and scene selection described below. See
navigation evidence.

### CarPlay-first map geometry

The stable current scene can consume a uniquely matched road graph from the
compatible Baltic Basic PSF60. Map updates are admitted by header, schema,
index and decoded graph validation, without release or hash pinning. One
background worker performs bounded discovery, decoding and matching; GL/scene
work remains on the render thread. Pending, stale, unavailable, unsupported or contradictory evidence keeps
CarPlay geometry. A handoff uses PSF only when both owners are freshly matched
and cover the complete original XML duration; otherwise the entire handoff uses
CarPlay. Entry/exit spacing comes from actual pavement geometry. There is no
new runtime setting and no map data is packaged. See
the source/limits and local checks.

Straight, unbranched CarPlay diagrams can independently use the current PSF
road's class for original XML widths and colors. This needs a unique axis match
from fresh position/course, at least 2 m/s, and owned active navigation; phone
junction angles and maneuver-distance freshness are not required. The route and
arrow remain phone-derived. Ambiguous position, expiry or source retirement
revoke the class. A current-road match cannot style a turn, side road or exit.
During a push/settling, each scene retains its initial class decision and original
fix lease; late results cannot change widths mid-animation. `kind=0` can therefore
have `verified=1`: map-confirmed straight-road style, not PSF junction geometry.

The same accepted latest-owner axes can refine the stock Head-Up BAP descriptor
through an optional owned event on the existing socket. It carries only semantic
angles and remaining freshness, independently of the outgoing animation scene.
See HUD ownership, protocol and checks.

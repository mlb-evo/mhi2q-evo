#!/bin/bash
# Build the QNX/ARMv7 cluster maneuver renderer in Docker.
#
# Sources follow luka-dev/mib2q-carplay-rgi maneuver_render (2026-11-01) with
# diagnostics routed through the project async logger. All renderer sources use C99.
#
#   ./scripts/build_renderers.sh            # build maneuver_render
#   ./scripts/build_renderers.sh grid       # maneuver_render with -DCR_DEBUG_GRID
#
# Outputs: build/maneuver_render, build/libmaneuver_scene.a (written via the mount).
#
# BSP note: libscreen / libEGL / libGLESv2 export their client API only on the unit
# (generic SDP lacks them).  We synthesize IMPORT STUBS (symbol names, empty bodies,
# correct SONAME) so the link resolves; at runtime the binary binds to the unit's real
# libs.  `--allow-shlib-undefined` defers each BSP lib's own transitive deps to the unit.
set -e

[ "$#" -le 1 ] || { echo "usage: ./scripts/build_renderers.sh [grid]"; exit 2; }
[ "$#" -eq 0 ] || [ "$1" = "grid" ] || { echo "usage: ./scripts/build_renderers.sh [grid]"; exit 2; }

IMG=qnx65-armv7-toolchain:latest
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
GRID=""
[ "$1" = "grid" ] && GRID="-DCR_DEBUG_GRID"

if ! docker image inspect "$IMG" >/dev/null 2>&1; then
    echo "ERROR: docker image '$IMG' not found."
    exit 1
fi

python3 "$PROJECT_DIR/tools/firmware/embed_stock_renderer_resources.py"

echo "=== Cluster Renderer Build (Docker $IMG) ==="

docker run --rm --platform=linux/amd64 -v "$PROJECT_DIR":/src "$IMG" bash -c '
  set -e
  export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
  export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
  CC=arm-unknown-nto-qnx6.5.0eabi-gcc
  AR=arm-unknown-nto-qnx6.5.0eabi-ar
  NM=arm-unknown-nto-qnx6.5.0eabi-nm
  ABI_INCLUDE=/src/toolchain/qnx65-abi/include
  GRID="'"$GRID"'"
  mkdir -p /src/build/maneuver-scene-qnx

  # gen_stub <soname> <symbol-regex> <src-files...>  -> /tmp/<soname>
  gen_stub(){ local so="$1" rx="$2"; shift 2
    grep -rhoE "$rx" "$@" 2>/dev/null | sort -u | sed "s/.*/int &(){return 0;}/" > /tmp/st_$so.c
    $CC -shared -fPIC -Wl,-soname,"$so" /tmp/st_$so.c -o /tmp/"$so"
  }

  echo "--- maneuver_render ---"
  cd /src/src/maneuver_render
  MR_SRCS="main.c render.c maneuver.c route_path.c server.c stock_resources.c stock_resource_png.c stock_bitmap.c stock_kdk_geometry.c stock_kdk_crossing.c stock_kdk_offset.c stock_kdk_arrow.c stock_kdk_camera.c stock_exit_curve.c stock_exit_axis.c stock_exit_strip.c stock_exit_road.c stock_exit_road_scene.c stock_exitview.c ../common/navigation/exit_model.c stock_camera_animation.c stock_path_trim.c stock_material.c stock_road_geometry.c stock_route_geometry.c stock_original.c ../../third_party/monocypher/monocypher.c ../../third_party/monocypher/monocypher-ed25519.c stock_runtime.c stock_runtime_math.c stock_texture.c stock_program.c stock_specular.c ../common/navigation/scene_decision.c lane_panel.c platform_qnx.c ../common/cluster_surface.c ../common/async_log.c"
  gen_stub libscreen.so.1  "\bscreen_[a-z_]+"      $MR_SRCS
  gen_stub libEGL.so.1     "\begl[A-Z][A-Za-z0-9]+" $MR_SRCS
  gen_stub libGLESv2.so.1  "\bgl[A-Z][A-Za-z0-9]+"  $MR_SRCS
  SCENE_OBJECTS=""
  for source in scene/scene.c scene/geometry.c scene/layout.c; do
    object=/src/build/maneuver-scene-qnx/$(basename "$source" .c).o
    $CC -O2 -std=gnu99 -Wall -Wextra \
        -D__QNX__ -DPLATFORM_QNX -fdata-sections -ffunction-sections $GRID \
        -I. -I../common -I"$ABI_INCLUDE" -c "$source" -o "$object"
    SCENE_OBJECTS="$SCENE_OBJECTS $object"
  done
  rm -f /src/build/libmaneuver_scene.a
  $AR rcs /src/build/libmaneuver_scene.a $SCENE_OBJECTS
  $CC -O2 -std=gnu99 -Wall -D__QNX__ -DPLATFORM_QNX -fdata-sections -ffunction-sections $GRID \
      -I. -I../common -I"$ABI_INCLUDE" $MR_SRCS $SCENE_OBJECTS \
      -o /src/build/maneuver_render \
      -Wl,--gc-sections -Wl,--allow-shlib-undefined \
      -L/tmp -l:libscreen.so.1 -l:libEGL.so.1 -l:libGLESv2.so.1 -lsocket -lm
  echo "  built build/maneuver_render"

  echo "--- verify (ARM ELF, no emutls, process logger) ---"
  B=/src/build/maneuver_render
  m=$(arm-unknown-nto-qnx6.5.0eabi-readelf -h "$B" | awk -F: "/Machine/{print \$2}" | tr -d " ")
  e=$($NM "$B" 2>/dev/null | grep -ci emutls || true)
  echo "  maneuver_render: machine=$m emutls=$e"
  if $NM "$B" | grep -Eq " T (cr_stock_psf_(open|query)|cr_map_match|cr_stock_psf_provider_)"; then
    echo "ERROR: navigation acquisition or matching linked into renderer"
    exit 1
  fi
  [ "$e" = 0 ] || { echo "ERROR: emutls in maneuver_render"; exit 1; }
  for symbol in cp_log_start cp_log_printf cp_log_stop; do
    $NM "$B" | grep -q " T $symbol$" || {
      echo "ERROR: maneuver_render missing process logger symbol $symbol"
      exit 1
    }
  done
'

echo ""
echo "Done:"
ls -lh "$PROJECT_DIR/build/maneuver_render"

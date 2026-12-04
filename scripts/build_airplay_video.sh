#!/bin/bash
# Build the CarPlay decoder, session service and dmdt capture utility; host only.
set -euo pipefail
[ "$#" -eq 0 ] || { echo "usage: ./scripts/build_airplay_video.sh"; exit 2; }
case "$0" in */*) script_dir=${0%/*};; *) script_dir=.;; esac
SCRIPT_DIR="$(cd "$script_dir" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
CARPLAY_SUPERSAMPLING=${CARPLAY_SUPERSAMPLING:-1}
case "$CARPLAY_SUPERSAMPLING" in
    1) CARPLAY_SS_PERCENT=100;;
    1.25) CARPLAY_SS_PERCENT=125;;
    2) CARPLAY_SS_PERCENT=200;;
    *) echo "CARPLAY_SUPERSAMPLING must be 1, 1.25 or 2"; exit 2;;
esac
VIDEO_BUILD_DIR=${VIDEO_BUILD_DIR:-$PROJECT_DIR/build}
CARPLAY_VIDEO_MAIN=${CARPLAY_VIDEO_MAIN:-0}
case "$CARPLAY_VIDEO_MAIN" in 0|1) ;; *) echo "CARPLAY_VIDEO_MAIN must be 0 or 1"; exit 2;; esac
[ -z "${WIRELESS_VIDEO:-}" ] || { echo "WIRELESS_VIDEO retired; use CARPLAY_VIDEO_MAIN=1 or CARPLAY_DECODER_PROFILE=cluster-diagnostic"; exit 2; }
[ -z "${CARPLAY_WIRELESS_MAIN:-}" ] || { echo "Use CARPLAY_VIDEO_MAIN instead of CARPLAY_WIRELESS_MAIN"; exit 2; }
# The former presentation flag cannot select a headless main receiver anymore.
[ "${CARPLAY_MAIN_PRESENTATION:-1}" = 1 ] || { echo "Main decode-only profile retired; use CARPLAY_VIDEO_MAIN=1"; exit 2; }
main_flags=
headless=0
case "${CARPLAY_DECODER_PROFILE:-cluster}" in
    cluster) ;;
    cluster-diagnostic) main_flags=-DCARPLAY_CLUSTER_DIAGNOSTIC; headless=1;;
    main-display) main_flags=-DCARPLAY_MAIN_DISPLAY;;
    *) echo "CARPLAY_DECODER_PROFILE must be cluster, main-display or cluster-diagnostic"; exit 2;;
esac
if [ -n "$main_flags" ] || [ "$CARPLAY_VIDEO_MAIN" = 1 ]; then
    [ "$CARPLAY_SS_PERCENT" = 100 ] || { echo "Main/diagnostic decoder requires supersampling=1"; exit 2; }
fi
if [ "$CARPLAY_VIDEO_MAIN" = 1 ] && [ "$headless" = 1 ]; then
    echo "Main presentation requires a graphical decoder profile"; exit 2
fi
IMG=qnx65-armv7-toolchain:latest
docker image inspect "$IMG" >/dev/null
mkdir -p "$VIDEO_BUILD_DIR"
VP_BUILD_VERSION=$(git -C "$PROJECT_DIR" rev-parse --short=10 HEAD)
if ! git -C "$PROJECT_DIR" diff --quiet HEAD --; then VP_BUILD_VERSION="$VP_BUILD_VERSION-dirty"; fi
docker run --rm --network none --platform=linux/amd64 \
  -e CARPLAY_VIDEO_MAIN="$CARPLAY_VIDEO_MAIN" -e HEADLESS="$headless" -e MAIN_FLAGS="$main_flags" -e VP_BUILD_VERSION="$VP_BUILD_VERSION" -e CARPLAY_SS_PERCENT="$CARPLAY_SS_PERCENT" \
  -v "$PROJECT_DIR":/src:ro -v "$VIDEO_BUILD_DIR":/src/build \
  "$IMG" bash -c '
  set -euo pipefail
  export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
  export PATH=$QNX_HOST/usr/bin:$PATH
  CC=arm-unknown-nto-qnx6.5.0eabi-gcc
  NM=arm-unknown-nto-qnx6.5.0eabi-nm
  READELF=arm-unknown-nto-qnx6.5.0eabi-readelf
  SRCS="/src/src/common/async_log.c /src/src/carplay_video_decoder/log.c /src/src/carplay_video_decoder/main.c /src/src/common/carplay_video/intent.c /src/src/carplay_video_decoder/media.c /src/src/carplay_video_decoder/display.c /src/src/carplay_video_decoder/main_surface.c /src/src/carplay_video_decoder/metrics.c /src/src/carplay_video_decoder/overlay.c /src/src/carplay_video_decoder/geometry.c /src/src/common/cluster_surface.c"
  # Link-only BSP import stubs. Never copy these libraries to the HU.
  gen_stub() {
    local so="$1" rx="$2"
    grep -hoE "$rx" $SRCS /src/src/carplay_video_service/background.c | sort -u | sed "s/.*/int &(){return 0;}/" > /tmp/stub.c
    $CC -shared -fPIC -Wl,-soname,"$so" /tmp/stub.c -o "/tmp/$so"
  }
  gen_stub libscreen.so.1 "\bscreen_[a-z_]+"
  gen_stub libEGL.so.1 "\begl[A-Z][A-Za-z0-9]+"
  gen_stub libGLESv2.so.1 "\bgl[A-Z][A-Za-z0-9]+"
  decoder_libs="-L/tmp -l:libscreen.so.1 -l:libEGL.so.1 -l:libGLESv2.so.1 -lsocket"
  if [ "$HEADLESS" = 1 ]; then
    SRCS="/src/src/common/async_log.c /src/src/carplay_video_decoder/log.c /src/src/carplay_video_decoder/main.c /src/src/common/carplay_video/intent.c /src/src/carplay_video_decoder/media.c /src/src/carplay_video_decoder/display_headless.c /src/src/carplay_video_decoder/metrics.c /src/src/carplay_video_decoder/geometry.c"
    decoder_libs="-lsocket"
  fi
  $CC -O2 -std=gnu99 -Wall -Wextra -Werror -D__QNX__ \
    $MAIN_FLAGS -DCARPLAY_SS_PERCENT=$CARPLAY_SS_PERCENT -DVP_BUILD_VERSION=\"$VP_BUILD_VERSION\" \
    -fdata-sections -ffunction-sections \
    -I/src/third_party/openmax-il-1.1.2 -I/src/src/common -I/src/toolchain/qnx65-abi/include $SRCS \
    -o /src/build/carplay_video_decoder -Wl,--gc-sections -Wl,--allow-shlib-undefined \
    $decoder_libs
  if [ "$CARPLAY_VIDEO_MAIN" = 1 ]; then
    main_sources="$SRCS"
    main_decoder_flags=-DCARPLAY_MAIN_DISPLAY
    main_decoder_libs="$decoder_libs"
    [ "$HEADLESS" = 0 ] || { echo "Main presentation requires a graphical decoder profile"; exit 2; }
    $CC -O2 -std=gnu99 -Wall -Wextra -Werror -D__QNX__ $main_decoder_flags \
      -DVP_BUILD_VERSION=\"$VP_BUILD_VERSION\" -I/src/third_party/openmax-il-1.1.2 \
      -I/src/src/common -I/src/toolchain/qnx65-abi/include $main_sources \
      -o /src/build/wireless_video_decoder -Wl,--allow-shlib-undefined $main_decoder_libs
    $READELF -h /src/build/wireless_video_decoder | grep -Eq "Machine: +ARM$"
    if $NM /src/build/wireless_video_decoder | grep -qi emutls; then exit 1; fi
  fi
  service_sources=$(sed "s|^|/src/|" /src/src/carplay_video_service/sources.list)
  if [ "$CARPLAY_VIDEO_MAIN" = 1 ]; then
    service_sources="$service_sources $(sed "s|^|/src/|" /src/src/carplay_video_service/main_sources.list)"
  fi
  $CC -O2 -std=gnu99 -Wall -Wextra -Werror -D__QNX__ -DCARPLAY_VIDEO_MAIN=$CARPLAY_VIDEO_MAIN -DCARPLAY_SS_PERCENT=$CARPLAY_SS_PERCENT $service_sources /src/src/carplay_video_service/background.c /src/src/common/cluster_surface.c \
    -I/src/src/common -I/src/toolchain/qnx65-abi/include -o /src/build/carplay_video_service \
    -Wl,--allow-shlib-undefined -L/tmp -l:libscreen.so.1 -l:libEGL.so.1 -l:libGLESv2.so.1 -lsocket
  $READELF -h /src/build/carplay_video_service | grep -Eq "Machine: +ARM$"
  if $NM /src/build/carplay_video_service | grep -qi emutls; then exit 1; fi
  # The SDK linker supplies the PTY helpers from libc.a where needed.
  $CC -O2 -std=gnu99 -Wall -Wextra -Werror /src/src/dmdt_capture/dmdt_capture.c \
    -o /src/build/dmdt_capture
  $READELF -h /src/build/carplay_video_decoder | grep -Eq "Machine: +ARM$"
  if $NM /src/build/carplay_video_decoder | grep -qi emutls; then
    echo "REJECTED: emutls symbols"; exit 1
  fi
  if [ "$HEADLESS" = 1 ]; then
    if $NM -u /src/build/carplay_video_decoder | grep -Eq "(screen_|egl[A-Z]|gl[A-Z])"; then
      echo "REJECTED: graphics imports in headless decoder"; exit 1
    fi
  fi
  $READELF -d /src/build/carplay_video_decoder > /src/build/video-needed.txt
  grep NEEDED /src/build/video-needed.txt
  echo "carplay_video_decoder: ARM ELF, emutls=0"
  $READELF -h /src/build/dmdt_capture | grep -Eq "Machine: +ARM$"
  if $NM /src/build/dmdt_capture | grep -i emutls; then
    echo "REJECTED: dmdt_capture emutls symbols"; exit 1
  fi
  $READELF -d /src/build/dmdt_capture | grep NEEDED
  echo "dmdt_capture: ARM ELF, emutls=0"
'
cp "$SCRIPT_DIR/run_airplay_video.sh" "$VIDEO_BUILD_DIR/run_airplay_video.sh"
chmod +x "$VIDEO_BUILD_DIR/run_airplay_video.sh"
echo "Built: $VIDEO_BUILD_DIR/{carplay_video_decoder,carplay_video_service,dmdt_capture,run_airplay_video.sh}"

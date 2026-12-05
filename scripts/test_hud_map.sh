#!/bin/sh
# Local protocol and event-queue checks. No HU access or installation package.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/hud-map
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/hud_map_test.c -lm -o build/hud-map/packet-test
build/hud-map/packet-test
cc -std=c99 -D_DARWIN_C_SOURCE -Isrc/common -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    -ffunction-sections -fdata-sections -Wl,-dead_strip tests/hud_event_queue_test.c \
    -o build/hud-map/queue-test
build/hud-map/queue-test
sh scripts/test_renderer_packet_java.sh

docker run --rm --network none -v "$PWD":/src:ro eclipse-temurin:8-jdk-jammy sh -c '
    set -eu
    mkdir -p /tmp/hud-bap
    javac -source 1.4 -target 1.4 -Xlint:-options \
        -cp /src/build/carplay_hook.jar:/src/local_logs/p5092-analysis/P5092-lsd.jar \
        -d /tmp/hud-bap /src/java_patch/com/luka/carplay/bus/CarplayBus.java /src/java_patch/com/luka/carplay/rgd/*.java /src/tests/HudBapGeometryTest.java /src/tests/RouteTravelInfoTest.java
    java -cp /tmp/hud-bap:/src/build/carplay_hook.jar:/src/local_logs/p5092-analysis/P5092-lsd.jar \
        com.luka.carplay.rgd.HudBapGeometryTest /src/tests/fixtures/guidance-scene.hex /src/tests/fixtures/guidance-turn-continuation.hex
    java -cp /tmp/hud-bap:/src/build/carplay_hook.jar:/src/local_logs/p5092-analysis/P5092-lsd.jar \
        com.luka.carplay.rgd.RouteTravelInfoTest
'

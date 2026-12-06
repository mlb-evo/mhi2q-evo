#!/bin/sh
# Local manager/renderer wire and ownership checks, never a head-unit connection.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/guidance-scene.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/guidance_selection_test.c src/carplay_manager/navigation/view_selection.c -o "$work/selection"
"$work/selection"
cc -std=c99 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/guidance_owner_test.c src/carplay_manager/navigation/guidance.c src/carplay_manager/navigation/view_selection.c \
    src/common/navigation/exit_junction.c src/common/navigation/exit_identifier.c src/common/navigation/exit_records.c src/common/navigation/exit_rules.c src/common/navigation/exit_model.c \
    src/common/async_log.c -lpthread -lm -o "$work/owner"
"$work/owner"
cc -std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/guidance_scene_test.c src/common/navigation/scene_decision.c -lm -o "$work/wire"
docker run --rm --network none -v "$PWD":/src:ro -v "$work":/out eclipse-temurin:8-jdk-jammy sh -c '
    set -eu
    mkdir -p /tmp/classes
    javac -source 1.4 -target 1.4 -Xlint:-options -d /tmp/classes \
        /src/tests/map_probe_java_stubs/com/luka/carplay/framework/Log.java \
        /src/java_patch/com/luka/carplay/rgd/LaneGuidanceSnapshot.java \
        /src/java_patch/com/luka/carplay/rgd/NavigationSnapshot.java \
        /src/java_patch/com/luka/carplay/rgd/HudMapGeometry.java \
        /src/java_patch/com/luka/carplay/bus/CarplayBus.java \
        /src/java_patch/com/luka/carplay/rgd/GuidanceScene.java \
        /src/java_patch/com/luka/carplay/rgd/RendererServer.java \
        /src/tests/GuidanceSceneTest.java
    java -cp /tmp/classes com.luka.carplay.rgd.GuidanceSceneTest /src/tests/fixtures/guidance-scene.hex /out/java-packets.bin /src/tests/fixtures/guidance-straight-exit.hex /src/tests/fixtures/guidance-mixed-exit.hex /src/tests/fixtures/guidance-turn-continuation.hex /src/tests/fixtures/guidance-shared-left.hex /src/tests/fixtures/guidance-shared-right.hex
'
"$work/wire" "$work/java-packets.bin"

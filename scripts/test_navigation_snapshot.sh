#!/bin/sh
# Local source/parser and cross-language wire checks; no package or HU access.
set -eu
cd "${0%/*}/.."
mkdir -p build/navigation-snapshot-test
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/nav_position_test.c src/carplay_manager/vehicle_provider.c \
    src/carplay_manager/vehicle_measurements.c src/carplay_manager/iap2/iap2_vehicle.c \
    -o build/navigation-snapshot-test/position
build/navigation-snapshot-test/position
docker run --rm --network none -v "$PWD":/src:ro \
    -v "$PWD/build/navigation-snapshot-test":/out eclipse-temurin:8-jdk-jammy sh -c '
    set -eu
    mkdir -p /tmp/nav-test
    javac -source 1.4 -target 1.4 -Xlint:-options -d /tmp/nav-test \
        /src/tests/map_probe_java_stubs/com/luka/carplay/framework/Log.java \
        /src/java_patch/com/luka/carplay/rgd/LaneGuidanceSnapshot.java \
        /src/java_patch/com/luka/carplay/rgd/NavigationSnapshot.java \
        /src/java_patch/com/luka/carplay/rgd/HudMapGeometry.java \
        /src/java_patch/com/luka/carplay/bus/CarplayBus.java \
        /src/java_patch/com/luka/carplay/rgd/GuidanceScene.java \
        /src/java_patch/com/luka/carplay/rgd/RendererServer.java \
        /src/tests/NavigationSnapshotTest.java
    java -cp /tmp/nav-test com.luka.carplay.rgd.NavigationSnapshotTest \
        /src/tests/fixtures/navigation-snapshot.hex /out/java-wire.bin
'
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/nav_snapshot_test.c -o build/navigation-snapshot-test/snapshot
build/navigation-snapshot-test/snapshot build/navigation-snapshot-test/java-wire.bin

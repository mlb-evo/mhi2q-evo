#!/bin/sh
# Host protocol checks only; no deployment package or head-unit connection.
set -eu
cd "$(dirname "$0")/.."
docker run --rm --network none -v "$PWD":/src:ro eclipse-temurin:8-jdk-jammy sh -c '
    set -eu
    mkdir -p /tmp/renderer-packet-test
    javac -source 1.4 -target 1.4 -Xlint:-options -d /tmp/renderer-packet-test \
        /src/tests/map_probe_java_stubs/com/luka/carplay/framework/Log.java \
        /src/java_patch/com/luka/carplay/rgd/LaneGuidanceSnapshot.java \
        /src/java_patch/com/luka/carplay/rgd/NavigationSnapshot.java \
        /src/java_patch/com/luka/carplay/rgd/HudMapGeometry.java \
        /src/java_patch/com/luka/carplay/rgd/RendererServer.java \
        /src/tests/RendererManeuverPacketTest.java \
        /src/tests/HudMapGeometryTest.java \
        /src/tests/HudRendererOwnershipTest.java
    java -cp /tmp/renderer-packet-test com.luka.carplay.rgd.RendererManeuverPacketTest
    java -cp /tmp/renderer-packet-test com.luka.carplay.rgd.HudMapGeometryTest
    java -cp /tmp/renderer-packet-test com.luka.carplay.rgd.HudRendererOwnershipTest
'

#!/bin/bash
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
docker run --rm --network none -v "$PROJECT_DIR":/src:ro eclipse-temurin:8-jdk-jammy bash -c '
  set -e
  mkdir -p /tmp/probe-tests
  find /src/tests/map_probe_java_stubs -name "*.java" > /tmp/sources
  printf "%s\n" /src/java_patch/com/luka/carplay/core/Module.java \
    /src/java_patch/com/luka/carplay/core/ScreenModule.java \
    /src/java_patch/com/luka/carplay/core/MapConnection.java \
    /src/java_patch/com/luka/carplay/core/ClusterViewProfile.java \
    /src/tests/ClusterViewProfileTest.java \
    /src/java_patch/com/luka/carplay/core/ServiceMenuGesture.java \
    /src/tests/ServiceMenuGestureTest.java \
    /src/tests/ScreenMapProbeTest.java /src/tests/MapConnectionTest.java >> /tmp/sources
  javac -source 1.4 -target 1.4 -Xlint:-options -d /tmp/probe-tests @/tmp/sources
  java -cp /tmp/probe-tests com.luka.carplay.core.ServiceMenuGestureTest
  java -cp /tmp/probe-tests com.luka.carplay.core.ClusterViewProfileTest
  java -cp /tmp/probe-tests com.luka.carplay.core.MapConnectionTest
  java -cp /tmp/probe-tests com.luka.carplay.core.ScreenMapProbeTest
'

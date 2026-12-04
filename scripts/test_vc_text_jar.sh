#!/bin/bash
# Load the embedded VC text tables from the built hook JAR (run after build_java.sh).
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
JAR="$PROJECT_DIR/build/carplay_hook.jar"
[ -f "$JAR" ] || { echo "ERROR: build/carplay_hook.jar missing; run scripts/build_java.sh"; exit 1; }
docker run --rm --network none -v "$PROJECT_DIR":/src:ro eclipse-temurin:8-jdk-jammy bash -c '
  set -e
  mkdir -p /tmp/tests
  javac -source 1.4 -target 1.4 -Xlint:-options -cp /src/build/carplay_hook.jar -d /tmp/tests \
    /src/tests/VCTextDataJarTest.java
  java -Xverify:all -cp /tmp/tests:/src/build/carplay_hook.jar com.luka.carplay.rgd.VCTextDataJarTest
'

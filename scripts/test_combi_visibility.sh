#!/bin/bash
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
STOCK_JAR="${1:-$PROJECT_DIR/local_logs/p5092-analysis/P5092-lsd.jar}"
STOCK_JAR="$(cd "$(dirname "$STOCK_JAR")" && pwd)/$(basename "$STOCK_JAR")"
docker run --rm --network none -v "$PROJECT_DIR":/src:ro \
  -v "$STOCK_JAR":/stock.jar:ro eclipse-temurin:8-jdk-jammy bash -c '
  set -e
  mkdir -p /tmp/tests
  javac -source 1.4 -target 1.4 -Xlint:-options -cp /stock.jar -d /tmp/tests \
    /src/java_patch/com/luka/carplay/rgd/GatedCombiService.java \
    /src/tests/GatedCombiVisibilityTest.java
  java -Xverify:all -cp /tmp/tests:/stock.jar GatedCombiVisibilityTest
'

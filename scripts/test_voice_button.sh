#!/bin/bash
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
STOCK_JAR="${1:-$PROJECT_DIR/local_logs/p5092-analysis/P5092-lsd.jar}"
STOCK_JAR="$(cd "$(dirname "$STOCK_JAR")" && pwd)/$(basename "$STOCK_JAR")"
docker run --rm --network none -v "$PROJECT_DIR":/src:ro \
  -v "$STOCK_JAR":/stock.jar:ro eclipse-temurin:8-jdk-jammy bash -c '
  set -e
  mkdir -p /tmp/tests
  find /src/tests/voice_button_stubs -name "*.java" > /tmp/sources
  javac -source 1.4 -target 1.4 -Xlint:-options -cp /stock.jar -d /tmp/tests \
    @/tmp/sources /src/java_patch/com/luka/carplay/core/CarplayVoiceButton.java \
    /src/tests/CarplayVoiceButtonTest.java
  java -Xverify:all -cp /tmp/tests:/stock.jar CarplayVoiceButtonTest
  javac -XDignore.symbol.file -d /tmp/tests \
    /src/tools/java_patch/PatchVoiceButton.java /src/tests/VoiceButtonPatchTest.java
  java -Xverify:all -cp /tmp/tests VoiceButtonPatchTest /stock.jar
'

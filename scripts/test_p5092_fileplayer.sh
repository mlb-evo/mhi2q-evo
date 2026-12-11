#!/bin/sh
# Exercise the saved P5092 Media jobs with host doubles for the HU services.
set -eu
cd "${0%/*}/.."
docker run --rm --network none -v "$PWD":/src:ro eclipse-temurin:8-jdk-jammy sh -c '
    set -eu
    jar=/src/local_logs/p5092-analysis/P5092-lsd.jar
    classes=$(mktemp -d)
    javac -XDignore.symbol.file -d "$classes" \
        /src/tools/firmware/fileplayer/VerifyP5092FilePlayerEntry.java
    java -cp "$classes" VerifyP5092FilePlayerEntry "$jar"
    javac -source 1.4 -target 1.4 -Xlint:-options -cp "$jar" -d "$classes" \
        /src/tools/firmware/fileplayer/P5092FilePlayer.java \
        /src/tests/P5092FilePlayerLifecycleTest.java \
        /src/tests/P5092FilePlayerTest.java
    java -cp "$classes:$jar" P5092FilePlayerLifecycleTest
    java -cp "$classes:$jar" P5092FilePlayerTest
'

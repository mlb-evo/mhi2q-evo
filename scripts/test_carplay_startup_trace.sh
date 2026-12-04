#!/bin/sh
# Local Java fixture; no head-unit connection or firmware runtime.
set -eu
cd "${0%/*}/.."
docker run --rm --network none -v "$PWD":/src:ro eclipse-temurin:8-jdk-jammy sh -c '
set -eu
mkdir -p /tmp/startup-test
javac -source 1.4 -target 1.4 -Xlint:-options -d /tmp/startup-test \
    /src/tests/startup_trace_stubs/com/luka/carplay/framework/Log.java \
    /src/java_patch/com/luka/carplay/core/CarplayStartupTrace.java \
    /src/tests/CarplayStartupTraceTest.java
java -Xverify:all -cp /tmp/startup-test CarplayStartupTraceTest
'

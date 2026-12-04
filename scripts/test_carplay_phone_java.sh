#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
docker run --rm --network none -v "$PWD":/src:ro eclipse-temurin:8-jdk-jammy sh -c '
set -eu
mkdir -p /tmp/phone-tests
javac -source 1.4 -target 1.4 -Xlint:-options -cp /src/local_logs/p5092-analysis/P5092-lsd.jar -sourcepath /src/java_patch \
    -d /tmp/phone-tests /src/java_patch/de/audi/app/terminalmode/dsi/carplay/CarplayPhoneUpdates.java \
    /src/java_patch/de/audi/app/terminalmode/dsi/carplay/CarplayDSILifecycleController.java \
    /src/tests/CarplayPhoneUpdatesTest.java /src/tests/PhoneClusterBridgeTest.java \
    /src/tests/PhoneBapStockContractTest.java /src/tests/PhoneBapListLifecycleTest.java
java -Xverify:all -cp /tmp/phone-tests:/src/local_logs/p5092-analysis/P5092-lsd.jar CarplayPhoneUpdatesTest
java -Xverify:all -cp /tmp/phone-tests:/src/local_logs/p5092-analysis/P5092-lsd.jar PhoneClusterBridgeTest
java -Xverify:all -cp /tmp/phone-tests:/src/local_logs/p5092-analysis/P5092-lsd.jar PhoneBapStockContractTest
java -Xverify:all -cp /tmp/phone-tests:/src/local_logs/p5092-analysis/P5092-lsd.jar PhoneBapListLifecycleTest
'

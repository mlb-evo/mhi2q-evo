#!/bin/sh
# Exercise the saved P5092 Media jobs with host doubles for the HU services.
set -eu
cd "${0%/*}/.."
native_tests=$(mktemp -d)
trap 'rm -rf "$native_tests"' EXIT HUP INT TERM
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    src/hook_media/p5092_entry_lookup.c tests/p5092_entry_lookup_test.c \
    -o "$native_tests/entry_lookup"
"$native_tests/entry_lookup"
echo 'P5092 native lookup kernel: tuple ownership, stale IDs, capacity and string release PASS'
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/p5092_media_image_test.c third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c -o "$native_tests/media_image"
"$native_tests/media_image" "$native_tests/image"
echo 'P5092 media file gate: SHA-512, mutation/truncation and positive fcntl success PASS'
docker run --rm --network none -v "$PWD":/src:ro eclipse-temurin:8-jdk-jammy sh -c '
    set -eu
    jar=/src/local_logs/p5092-analysis/P5092-lsd.jar
    classes=$(mktemp -d)
    javac -XDignore.symbol.file -d "$classes" \
        /src/tools/firmware/fileplayer/VerifyP5092FilePlayerEntry.java \
        /src/tools/java_patch/PatchFilePlayerEntry.java
    java -cp "$classes" VerifyP5092FilePlayerEntry "$jar"
    javac -source 1.4 -target 1.4 -Xlint:-options -cp "$jar" -d "$classes" \
        /src/java_patch/com/luka/carplay/playback/P5092FilePlayer.java \
        /src/java_patch/com/luka/carplay/playback/PlaybackTrace.java \
        /src/java_patch/com/luka/carplay/playback/PlaybackEndpoint.java \
        /src/java_patch/com/luka/carplay/playback/PlaybackWire.java \
        /src/java_patch/com/luka/carplay/bus/CarplayBus.java \
        /src/tests/PlaybackEndpointTest.java \
        /src/java_patch/com/luka/carplay/playback/P5092VideoDisplay.java \
        /src/java_patch/com/luka/carplay/playback/P5092PlaybackAudio.java \
        /src/tests/P5092PlaybackAudioTest.java \
        /src/java_patch/com/luka/carplay/framework/Log.java \
        /src/tests/TestVideoOutput.java \
        /src/tests/P5092VideoDisplayTest.java \
        /src/java_patch/com/luka/carplay/playback/NativeEntrySource.java \
        /src/tests/P5092FilePlayerLifecycleTest.java \
        /src/tests/P5092FilePlayerTest.java \
        /src/tests/NativeEntrySourceTest.java \
        /src/tests/P5092EntrySeamTest.java
    java -cp "$classes" PatchFilePlayerEntry "$jar" "$classes"
    java -Xverify:all -cp "$classes:$jar" NativeEntrySourceTest
    java -Xverify:all -cp "$classes:$jar" P5092EntrySeamTest
    java -Xverify:all -cp "$classes:$jar" P5092FilePlayerLifecycleTest
    java -cp "$classes:$jar" P5092FilePlayerTest
    java -Xverify:all -cp "$classes:$jar" P5092VideoDisplayTest
    java -Xverify:all -cp "$classes:$jar" P5092PlaybackAudioTest
    java -Xverify:all -cp "$classes:$jar" PlaybackEndpointTest
'

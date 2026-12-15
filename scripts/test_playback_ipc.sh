#!/bin/sh
set -eu
cd "${0%/*}/.."
docker image inspect mhi2q-evo-host-tests:latest eclipse-temurin:8-jdk-jammy >/dev/null
docker build --pull=false --network none -f docker/playback-tests.Dockerfile -t mhi2q-evo-playback-tests docker
docker run --rm --network none -v "$PWD":/src:ro mhi2q-evo-playback-tests bash -c '
set -eu
cd /src
work=$(mktemp -d)
trap '\''rm -rf "$work"'\'' EXIT HUP INT TERM
cc -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g \
    -Dfcntl=cm_test_fcntl tests/playback_bus_fixture.c tests/carplay_manager_fcntl_shim.c \
    third_party/ireader-hls/hls-parser.c third_party/ireader-hls/hls-string.c src/carplay_manager/cluster/iphone_relay.c src/carplay_manager/cluster/playback_bus.c src/carplay_manager/airplay/playback_reply.c src/carplay_manager/cluster/cluster_bus.c \
    src/carplay_manager/session/event.c src/carplay_manager/airplay/plist.c src/carplay_manager/airplay/clock.c src/common/async_log.c \
    -o "$work/manager"
cc -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g -ffunction-sections -Wl,--gc-sections \
    -Dfcntl=cm_test_fcntl tests/iphone_relay_test.c tests/carplay_manager_fcntl_shim.c \
    third_party/ireader-hls/hls-parser.c third_party/ireader-hls/hls-string.c src/carplay_manager/cluster/{playback_bus,iphone_relay,cluster_bus}.c \
    src/carplay_manager/airplay/{http,control_records,playback_reply,plist,clock}.c \
    src/carplay_manager/session/{io,channel,command,parameter}.c src/common/async_log.c \
    src/common/crypto/crypto_primitives.c third_party/monocypher/{monocypher,monocypher-ed25519}.c -o "$work/relay"
python3 tests/iphone_relay_test.py "$work/relay"
python3 tests/iphone_relay_test.py "$work/relay" unknown-codecs
python3 tests/iphone_relay_test.py "$work/relay" redirect
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/hls_parser_test.c third_party/ireader-hls/hls-parser.c third_party/ireader-hls/hls-string.c \
    -o "$work/hls-parser"
"$work/hls-parser"
mkdir "$work/classes" "$work/tools"
find java_patch -name '*.java' > "$work/sources"
"$JAVA_HOME/bin/javac" -encoding UTF-8 -source 1.4 -target 1.4 -Xlint:-options \
    -cp local_logs/p5092-analysis/P5092-lsd.jar -d "$work/classes" @"$work/sources"
"$JAVA_HOME/bin/javac" -XDignore.symbol.file -d "$work/tools" tools/java_patch/PatchFilePlayerEntry.java
"$JAVA_HOME/bin/java" -cp "$work/tools" PatchFilePlayerEntry \
    local_logs/p5092-analysis/P5092-lsd.jar "$work/classes"
"$JAVA_HOME/bin/javac" -cp "$work/classes:local_logs/p5092-analysis/P5092-lsd.jar" \
    -d "$work/classes" tests/PlaybackEndpointFixture.java tests/TestVideoOutput.java
python3 tests/playback_ipc_test.py "$work/manager" "$JAVA_HOME/bin/java" -Xverify:all \
    -cp "$work/classes:local_logs/p5092-analysis/P5092-lsd.jar" PlaybackEndpointFixture
'

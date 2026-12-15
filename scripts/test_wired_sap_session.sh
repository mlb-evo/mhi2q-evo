#!/bin/sh
# Host processes and synthetic backend only; no HU or stock MFi access.
set -eu
cd "$(dirname "$0")/.."
sh scripts/test_airplay.sh
mkdir -p build/wired-sap-host
host_flags='-std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g'
cc $host_flags tests/mfi_sap_session_protocol_test.c src/common/mfi/mfi_sap_session_protocol.c \
    -o build/wired-sap-host/protocol_test
build/wired-sap-host/protocol_test
cc $host_flags tests/mfi_sap_session_helper_fixture.c src/common/mfi/mfi_sap_session_protocol.c \
    src/common/async_log.c -o build/wired-sap-host/helper
cc $host_flags tests/mfi_sap_session_client_test.c src/carplay_manager/usb/airplay/sap.c \
    src/carplay_manager/usb/airplay/screen_keys.c src/common/crypto/crypto_primitives.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    src/carplay_manager/usb/airplay/mfi_sap_session_client.c src/common/mfi/mfi_sap_session_protocol.c \
    src/common/async_log.c -o build/wired-sap-host/client_test
python3 tests/mfi_sap_session_test.py build/wired-sap-host/helper build/wired-sap-host/client_test
cc $host_flags -c tests/carplay_manager_fcntl_shim.c -o build/wired-sap-host/fcntl_shim.o
cc $host_flags -Dfcntl=cm_test_fcntl tests/mfi_sap_session_helper_fixture.c \
    src/common/mfi/mfi_sap_session_protocol.c src/common/async_log.c \
    build/wired-sap-host/fcntl_shim.o -o build/wired-sap-host/helper_positive_fcntl
cc $host_flags -Dfcntl=cm_test_fcntl -include tests/mss_spawn_shim.h \
    tests/mfi_sap_session_client_test.c src/carplay_manager/usb/airplay/sap.c \
    src/carplay_manager/usb/airplay/screen_keys.c src/common/crypto/crypto_primitives.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    src/carplay_manager/usb/airplay/mfi_sap_session_client.c src/common/mfi/mfi_sap_session_protocol.c \
    src/common/async_log.c build/wired-sap-host/fcntl_shim.o \
    -o build/wired-sap-host/client_native_fcntl
python3 tests/mfi_sap_session_test.py build/wired-sap-host/helper_positive_fcntl \
    build/wired-sap-host/client_native_fcntl
cc $host_flags src/mfi_sap_session_helper/mfi_sap_session_helper.c \
    src/common/mfi/mfi_sap_session_protocol.c src/common/mfi/mfi_sap_session_backend.c \
    src/common/mfi/mfi_backend.c src/common/async_log.c \
    -o build/wired-sap-host/helper_fingerprint_gate
build/wired-sap-host/client_test "$PWD/build/wired-sap-host/helper_fingerprint_gate" authfail
cc $host_flags tests/wired_screen_keys_test.c src/carplay_manager/usb/airplay/screen_keys.c \
    src/carplay_manager/usb/airplay/sap.c src/carplay_manager/usb/airplay/mfi_sap_session_client.c \
    src/common/mfi/mfi_sap_session_protocol.c src/common/crypto/crypto_primitives.c \
    src/common/async_log.c third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c -o build/wired-sap-host/screen_keys_test
python3 tests/wired_screen_keys_test.py build/wired-sap-host/screen_keys_test

control_sources='tests/wired_control_test.c src/carplay_manager/profile/info.c src/carplay_manager/profile/modes.c src/carplay_manager/usb/airplay/control.c src/carplay_manager/session/request.c src/carplay_manager/session/parameter.c src/carplay_manager/session/profile.c src/carplay_manager/session/io.c src/carplay_manager/session/channel.c src/carplay_manager/airplay/control_records.c src/carplay_manager/session/lifetime.c src/carplay_manager/session/phase.c
src/carplay_manager/usb/airplay/sap.c src/carplay_manager/usb/airplay/screen_keys.c
src/carplay_manager/airplay/http.c src/carplay_manager/airplay/plist.c
src/carplay_manager/usb/airplay/mfi_sap_session_client.c src/common/mfi/mfi_sap_session_protocol.c
src/common/crypto/crypto_primitives.c src/common/async_log.c
third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c'
cc $host_flags $control_sources -o build/wired-sap-host/control_test
python3 tests/wired_control_test.py build/wired-sap-host/control_test build/wired-sap-host/helper
cc $host_flags -Dfcntl=cm_test_fcntl -include tests/mss_spawn_shim.h $control_sources \
    build/wired-sap-host/fcntl_shim.o -o build/wired-sap-host/control_native_fcntl
python3 tests/wired_control_test.py build/wired-sap-host/control_native_fcntl build/wired-sap-host/helper_positive_fcntl

cc $host_flags tests/wired_control_info_test.c ${control_sources#tests/wired_control_test.c} \
    -o build/wired-sap-host/info_test
build/wired-sap-host/info_test

session_sources="src/carplay_manager/usb/airplay/settings.c src/carplay_manager/airplay/settings_packages.c src/carplay_manager/usb/airplay/audio.c src/carplay_manager/session/audio.c src/carplay_manager/session/video.c src/carplay_manager/session/command.c src/carplay_manager/session/event.c src/carplay_manager/session/hmi.c src/carplay_manager/session/feedback.c src/carplay_manager/session/streams.c src/carplay_manager/session/session.c src/carplay_manager/session/engine.c src/carplay_manager/audio_helper.c src/common/wireless_audio/audio_ipc.c src/carplay_manager/usb/airplay/session.c src/carplay_manager/session/buffered_setup.c src/carplay_manager/session/buffered.c src/common/wireless_audio/buffered_audio.c src/carplay_manager/airplay/setup.c src/carplay_manager/profile/screen_commands.c src/common/carplay_video/receiver_ipc.c"
cc $host_flags tests/wired_settings_test.c src/carplay_manager/airplay/settings_packages.c \
    src/carplay_manager/airplay/setup.c src/carplay_manager/airplay/plist.c \
    src/carplay_manager/session/io.c src/common/async_log.c third_party/monocypher/monocypher.c -o build/wired-sap-host/settings_test
build/wired-sap-host/settings_test
server_sources="tests/wired_server_test.c $(cat tests/wired_server_sources.list)"
cc $host_flags $server_sources -o build/wired-sap-host/server_test
python3 tests/wired_server_test.py build/wired-sap-host/server_test build/wired-sap-host/helper
cc $host_flags -Dfcntl=cm_test_fcntl -include tests/mss_spawn_shim.h $server_sources \
    build/wired-sap-host/fcntl_shim.o -o build/wired-sap-host/server_native_fcntl
python3 tests/wired_server_test.py build/wired-sap-host/server_native_fcntl build/wired-sap-host/helper_positive_fcntl

cc $host_flags $session_sources tests/wired_usb_interface_test.c src/carplay_manager/airplay/clock.c \
    src/carplay_manager/dnssd/runtime.c src/carplay_manager/usb/airplay/mdns.c ${control_sources#tests/wired_control_test.c} \
    -o build/wired-sap-host/interface_test
build/wired-sap-host/interface_test

cc $host_flags -dynamiclib tests/wired_dnssd_mock.c -o build/wired-sap-host/dnssd.dylib
cc $host_flags -DWIRED_MDNS_TEST tests/wired_mdns_test.c \
    src/carplay_manager/dnssd/runtime.c src/carplay_manager/usb/airplay/mdns.c src/carplay_manager/profile/info.c src/carplay_manager/profile/modes.c \
    src/carplay_manager/airplay/plist.c src/common/async_log.c -o build/wired-sap-host/mdns_test
build/wired-sap-host/mdns_test "$PWD/build/wired-sap-host/dnssd.dylib"
cc $host_flags -DWIRED_MDNS_TEST -Dfcntl=cm_test_fcntl tests/wired_mdns_test.c \
    src/carplay_manager/dnssd/runtime.c src/carplay_manager/usb/airplay/mdns.c src/carplay_manager/profile/info.c src/carplay_manager/profile/modes.c \
    src/carplay_manager/airplay/plist.c src/common/async_log.c build/wired-sap-host/fcntl_shim.o \
    -o build/wired-sap-host/mdns_positive_fcntl
build/wired-sap-host/mdns_positive_fcntl "$PWD/build/wired-sap-host/dnssd.dylib"

mkdir -p build/wired-sap-host/mdns-runtime
cc $host_flags tests/wired_mdns_daemon_fixture.c -o build/wired-sap-host/mdns-daemon-fixture
cc $host_flags -include tests/wired_mdns_daemon_fixture.h tests/wired_mdns_daemon_test.c \
    src/carplay_manager/dnssd/runtime.c src/carplay_manager/usb/airplay/mdns.c src/carplay_manager/profile/info.c src/carplay_manager/profile/modes.c \
    src/carplay_manager/airplay/plist.c src/common/async_log.c -o build/wired-sap-host/mdns_daemon_test
build/wired-sap-host/mdns_daemon_test "$PWD/build/wired-sap-host/dnssd.dylib"
cc $host_flags -Dfcntl=cm_test_fcntl -include tests/wired_mdns_daemon_fixture.h \
    tests/wired_mdns_daemon_test.c src/carplay_manager/dnssd/runtime.c src/carplay_manager/usb/airplay/mdns.c \
    src/carplay_manager/profile/info.c src/carplay_manager/profile/modes.c src/carplay_manager/airplay/plist.c \
    src/common/async_log.c build/wired-sap-host/fcntl_shim.o \
    -o build/wired-sap-host/mdns_daemon_positive_fcntl
build/wired-sap-host/mdns_daemon_positive_fcntl "$PWD/build/wired-sap-host/dnssd.dylib"

cc $host_flags -D_DARWIN_C_SOURCE=1 -Dfcntl=cm_test_fcntl \
    -include tests/dnssd_spawn_shim.h -include tests/wired_mdns_daemon_fixture.h \
    tests/wired_mdns_daemon_test.c src/carplay_manager/dnssd/runtime.c \
    src/carplay_manager/usb/airplay/mdns.c src/carplay_manager/profile/info.c src/carplay_manager/profile/modes.c \
    src/carplay_manager/airplay/plist.c src/common/async_log.c build/wired-sap-host/fcntl_shim.o \
    -o build/wired-sap-host/mdns_daemon_native_map
build/wired-sap-host/mdns_daemon_native_map "$PWD/build/wired-sap-host/dnssd.dylib"
build/wired-sap-host/mdns_daemon_native_map "$PWD/build/wired-sap-host/dnssd.dylib" closed-stdio

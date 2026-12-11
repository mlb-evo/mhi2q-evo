#!/bin/sh
# Actual USB iAP2/MFi worker. Parent-owned network lifecycle is checked separately.
set -eu
cd "${0%/*}/.."
mkdir -p build/wired-usb-bridge
host_flags='-std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g'
cc $host_flags -c src/carplay_manager/usb/worker.c -o build/wired-usb-bridge/usb_worker.o
cc $host_flags -DMSS_SESSION_EMBEDDED \
    src/carplay_manager/carplay_manager.c src/carplay_manager/smartphone_native.c \
    tests/carplay_manager_host_services.c $(cat tests/carplay_manager_runtime_sources.list) \
    src/carplay_manager/usb/supervisor.c \
    src/carplay_manager/usb/iap2_link.c src/carplay_manager/usb/iap2_identity.c src/carplay_manager/usb/identity_child.c \
    build/wired-usb-bridge/usb_worker.o \
    src/common/carplay_session_descriptor.c src/common/iap2/iap2_identity.c src/carplay_manager/iap2/iap2_vehicle.c src/carplay_manager/mfi_auth_job.c src/common/async_log.c \
    src/carplay_manager/profile/info.c src/carplay_manager/dnssd/runtime.c src/carplay_manager/usb/airplay/mdns.c \
    src/carplay_manager/usb/airplay/settings.c src/carplay_manager/airplay/settings_packages.c src/carplay_manager/usb/airplay/audio.c src/carplay_manager/session/audio.c src/carplay_manager/session/video.c src/carplay_manager/session/command.c src/carplay_manager/session/event.c src/carplay_manager/session/hmi.c src/carplay_manager/session/request.c src/carplay_manager/session/parameter.c src/carplay_manager/session/profile.c src/carplay_manager/session/io.c src/carplay_manager/session/channel.c src/carplay_manager/airplay/control_records.c src/carplay_manager/session/feedback.c src/carplay_manager/session/streams.c src/carplay_manager/session/session.c src/carplay_manager/session/engine.c src/carplay_manager/session/lifetime.c src/carplay_manager/session/phase.c src/carplay_manager/audio_helper.c src/common/wireless_audio/audio_ipc.c src/carplay_manager/usb/airplay/session.c src/carplay_manager/session/buffered_setup.c src/carplay_manager/session/buffered.c src/common/wireless_audio/buffered_audio.c src/carplay_manager/airplay/setup.c src/carplay_manager/profile/screen_commands.c src/carplay_manager/profile/modes.c src/common/carplay_video/receiver_ipc.c src/carplay_manager/usb/airplay/server.c src/carplay_manager/usb/airplay/control.c \
    src/carplay_manager/usb/airplay/sap.c src/carplay_manager/usb/airplay/screen_keys.c \
    src/carplay_manager/usb/airplay/mfi_sap_session_client.c src/common/mfi/mfi_sap_session_protocol.c \
    src/common/mfi/mfi_sap_session_backend.c src/common/mfi/mfi_backend.c \
    src/mfi_sap_session_helper/mfi_sap_session_helper.c src/common/crypto/crypto_primitives.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    src/carplay_manager/airplay/http.c src/carplay_manager/airplay/plist.c src/carplay_manager/airplay/clock.c \
    -o build/wired-usb-bridge/carplay_manager
python3 tests/carplay_manager_session_test.py build/wired-usb-bridge/carplay_manager
# The same executable's fd3 helper mode must reach the real fingerprint guard,
# not public manager startup. No stock firmware library is available on host.
python3 - <<'PYTEST'
from pathlib import Path
import subprocess
p = subprocess.run(['build/wired-sap-host/client_test',
                    str(Path('build/wired-usb-bridge/carplay_manager').resolve()), 'authfail'],
                   capture_output=True, check=True)
assert b'mfi_sap_session=exchange_failed stage=fingerprint' in p.stderr, p.stderr
assert b'carplay_manager=usage' not in p.stderr
PYTEST

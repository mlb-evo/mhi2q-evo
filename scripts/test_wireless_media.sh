#!/bin/sh
set -eu
cd "${0%/*}/.."
mkdir -p build/wireless-media-test
python3 scripts/build_fdk_aac.py --sanitize build/fdk-host-sanitize
cc=${CC:-cc}
flags='-std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined'
$cc $flags -Ithird_party/fdk-aac/libSYS/include tests/carplay_aac_decoder_test.c \
    src/carplay_audio_service/aac_decoder.c third_party/monocypher/monocypher.c \
    build/fdk-host-sanitize/libfdk-aac.a -o build/wireless-media-test/aac
build/wireless-media-test/aac
$cc $flags tests/wireless_media_hmi_test.c src/carplay_manager/dsicarplay/dsicarplay_provider.c src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_now_playing.c \
    src/carplay_manager/airplay/clock.c src/carplay_manager/airplay/plist.c \
    src/carplay_manager/profile/modes.c src/common/async_log.c -o build/wireless-media-test/hmi
$cc $flags tests/wireless_audio_ipc_test.c src/common/wireless_audio/audio_ipc.c third_party/monocypher/monocypher.c -o build/wireless-media-test/ipc
build/wireless-media-test/ipc
build/wireless-media-test/hmi
sh scripts/build_carplay_audio_service_host.sh build/wireless-media-test/helper-MOCK-DRIVER
WAI_HOST_SOURCE=tests/carplay_audio_status_test.c sh scripts/build_carplay_audio_service_host.sh build/wireless-media-test/status
build/wireless-media-test/status
python3 - <<'PY'
from pathlib import Path
import struct
src=Path('tests/fixtures/wireless-media')
out=Path('build/wireless-media-test')
(out/'setup-restart').write_bytes(bytes.fromhex((src/'setup-restart.hex').read_text()))
(out/'setup').write_bytes(bytes.fromhex((src/'setup.hex').read_text()))
(out/'queue-udp').write_bytes(b''.join(struct.pack('>H',len(p))+p for p in
    (bytes.fromhex(line) for line in (src/'queue-udp.hex').read_text().splitlines())))
(out/'udp').write_bytes(b''.join(struct.pack('>H',len(p))+p for p in
    (bytes.fromhex(line) for line in (src/'udp.hex').read_text().splitlines())))
PY
$cc $flags tests/wireless_compressed_session_test.c \
    src/carplay_audio_service/audio_session.c src/common/wireless_audio/wireless_audio_codec.c \
    src/common/crypto/crypto_primitives.c src/common/iap2/iap2_tunnel_key.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    -o build/wireless-media-test/compressed
build/wireless-media-test/compressed build/wireless-media-test/queue-udp
WIRELESS_HOST_SOURCE=tests/wireless_media_receiver_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-media-test/receiver
build/wireless-media-test/receiver build/wireless-media-test/setup build/wireless-media-test/udp \
    "$PWD/build/wireless-media-test/helper-MOCK-DRIVER" build/wireless-media-test/setup-restart

# Historical SDK docs describe the previous mask, SDK6.5 the requested mask.
WAI_TEST_PLUGIN_OLD_MASK=1 build/wireless-media-test/receiver build/wireless-media-test/setup build/wireless-media-test/udp \
    "$PWD/build/wireless-media-test/helper-MOCK-DRIVER" build/wireless-media-test/setup-restart

WAI_TEST_UNDERRUN=1 build/wireless-media-test/receiver build/wireless-media-test/setup build/wireless-media-test/udp \
    "$PWD/build/wireless-media-test/helper-MOCK-DRIVER" build/wireless-media-test/setup-restart

WAI_TEST_OWNER_WAIT=1 build/wireless-media-test/receiver build/wireless-media-test/setup build/wireless-media-test/udp \
    "$PWD/build/wireless-media-test/helper-MOCK-DRIVER" build/wireless-media-test/setup-restart

WAI_TEST_OWNER_WAIT=1 WAI_TEST_OWNER_BEFORE_ACK=1 build/wireless-media-test/receiver build/wireless-media-test/setup build/wireless-media-test/udp \
    "$PWD/build/wireless-media-test/helper-MOCK-DRIVER" build/wireless-media-test/setup-restart

for failure in WAI_TEST_OWNER_TIMEOUT WAI_TEST_OWNER_SESSION_END WAI_TEST_START_GATE WAI_TEST_BAD_CONFIG WAI_TEST_STALE_CONTROL WAI_TEST_PARENT_TIMEOUT WAI_TEST_OPEN_FAIL WAI_TEST_PARAMS_FAIL WAI_TEST_SPAWN_FAIL WAI_TEST_KILL WAI_TEST_CANCEL WAI_TEST_ACK_TIMEOUT WAI_TEST_PREPARE_TIMEOUT WAI_TEST_DRIVER_PREPARE_TIMEOUT WAI_TEST_DRIVER_FAIL WAI_TEST_DRIVER_BLOCK WAI_TEST_UNDERRUN_LOOP WAI_TEST_REPREPARE_FAIL WAI_TEST_RESUME_ACK_TIMEOUT; do
    env "$failure=1" build/wireless-media-test/receiver build/wireless-media-test/setup build/wireless-media-test/udp \
        "$PWD/build/wireless-media-test/helper-MOCK-DRIVER" build/wireless-media-test/setup-restart
done

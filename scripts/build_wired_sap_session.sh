#!/bin/sh
# Offline development artifacts only; no installation or active CarPlay listener.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/wired-sap-session
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/wired-sap-session":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
cc=arm-unknown-nto-qnx6.5.0eabi-gcc
$cc -std=c99 -Wall -Wextra -Werror -O2 \
    src/mfi_sap_session_helper/mfi_sap_session_helper.c \
    src/common/mfi/mfi_sap_session_protocol.c src/common/mfi/mfi_sap_session_backend.c \
    src/common/mfi/mfi_backend.c src/common/async_log.c -o /out/mfi_sap_session_helper
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/usb/airplay/mfi_sap_session_client.c \
    -o /out/mfi_sap_session_client.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/common/mfi/mfi_sap_session_protocol.c \
    -o /out/mfi_sap_session_protocol.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/usb/airplay/sap.c \
    -o /out/wired_security.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/usb/airplay/screen_keys.c \
    -o /out/wired_screen_keys.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/usb/airplay/settings.c -o /out/wired_settings.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/airplay/settings_packages.c -o /out/settings_packages.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/usb/airplay/server.c \
    -o /out/wired_server.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/profile/info.c -o /out/info.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/profile/modes.c -o /out/modes.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/profile/screen_commands.c -o /out/screen_commands.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/common/carplay_video/receiver_ipc.c -o /out/receiver_ipc.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/audio_helper.c -o /out/audio_helper.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/common/wireless_audio/audio_ipc.c -o /out/audio_ipc.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/audio.c -o /out/session_audio.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/video.c -o /out/session_video.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/command.c -o /out/session_command.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/event.c -o /out/session_event.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/hmi.c -o /out/session_hmi.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/request.c -o /out/session_request.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/parameter.c -o /out/session_parameter.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/profile.c -o /out/session_profile.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/io.c -o /out/session_io.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/channel.c -o /out/session_channel.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/airplay/control_records.c -o /out/control_records.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/feedback.c -o /out/session_feedback.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/streams.c -o /out/session_streams.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/session.c -o /out/session_session.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/engine.c -o /out/session_engine.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/lifetime.c -o /out/session_lifetime.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/phase.c -o /out/session_phase.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/buffered_setup.c -o /out/session_buffered_setup.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/session/buffered.c -o /out/session_buffered.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/common/wireless_audio/buffered_audio.c -o /out/buffered_audio.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/usb/airplay/audio.c -o /out/wired_audio.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/usb/airplay/session.c -o /out/wired_session.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/dnssd/runtime.c \
    -o /out/dnssd_runtime.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/usb/airplay/mdns.c \
    -o /out/wired_mdns.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/usb/airplay/control.c \
    -o /out/wired_control.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/airplay/http.c \
    -o /out/http.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/airplay/setup.c -o /out/setup.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/airplay/plist.c \
    -o /out/plist.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/common/crypto/crypto_primitives.c \
    -o /out/crypto_primitives.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c third_party/monocypher/monocypher.c \
    -o /out/monocypher.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c third_party/monocypher/monocypher-ed25519.c \
    -o /out/monocypher-ed25519.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -c src/carplay_manager/airplay/clock.c \
    -o /out/clock.o
rm -f /out/libwired_airplay_security.a /out/wired_info.o
arm-unknown-nto-qnx6.5.0eabi-ar rcs /out/libwired_airplay_security.a \
    /out/wired_settings.o /out/settings_packages.o /out/wired_audio.o /out/session_audio.o /out/session_video.o /out/session_command.o /out/session_event.o /out/session_hmi.o /out/session_request.o /out/session_parameter.o /out/session_profile.o /out/session_io.o /out/session_channel.o /out/control_records.o /out/session_feedback.o /out/session_streams.o /out/session_session.o /out/session_engine.o /out/session_lifetime.o /out/session_phase.o /out/session_buffered_setup.o /out/session_buffered.o /out/buffered_audio.o /out/audio_helper.o /out/audio_ipc.o /out/dnssd_runtime.o /out/info.o /out/modes.o /out/screen_commands.o /out/receiver_ipc.o /out/wired_session.o /out/setup.o /out/wired_mdns.o /out/clock.o /out/wired_server.o /out/wired_control.o /out/http.o /out/plist.o \
    /out/wired_security.o /out/wired_screen_keys.o /out/mfi_sap_session_client.o \
    /out/mfi_sap_session_protocol.o /out/crypto_primitives.o /out/monocypher.o /out/monocypher-ed25519.o
$cc -std=c99 -Wall -Wextra -Werror -O2 -Wl,--export-dynamic tests/wired_sap_link_probe.c \
    /out/libwired_airplay_security.a src/common/async_log.c -lsocket -o /out/wired_sap_link_probe
arm-unknown-nto-qnx6.5.0eabi-readelf -d /out/mfi_sap_session_helper
'
python3 - <<'PY'
import hashlib,json
from pathlib import Path
out=Path('build/wired-sap-session')
files=('wired_settings.o','settings_packages.o','session_streams.o','session_session.o','session_engine.o','session_lifetime.o','session_phase.o','session_command.o','session_event.o','session_hmi.o','session_request.o','session_parameter.o','session_profile.o','session_io.o','session_channel.o','control_records.o','session_feedback.o','session_video.o','session_audio.o','setup.o','wired_audio.o','audio_helper.o','audio_ipc.o','mfi_sap_session_helper','mfi_sap_session_client.o','mfi_sap_session_protocol.o','wired_security.o','wired_screen_keys.o','dnssd_runtime.o','info.o','modes.o','screen_commands.o','receiver_ipc.o','wired_session.o','wired_mdns.o','wired_control.o','wired_server.o','clock.o','http.o','plist.o','crypto_primitives.o','monocypher.o','monocypher-ed25519.o','libwired_airplay_security.a','wired_sap_link_probe')
sources=set(Path('src/common/mfi').glob('mfi_sap_session*'))
sources.update(Path('src/carplay_manager/session').glob('*.[ch]'))
sources.update(Path('src/carplay_manager/airplay').glob('setup.[ch]'))
sources.update(Path('src/carplay_manager/dnssd').glob('*.[ch]'))
sources.update(Path('src/common').rglob('*.h'))
sources.update(Path('src/common/carplay').glob('*.c'))
sources.add(Path('src/common/carplay_video/receiver_ipc.c'))
sources.update(Path('src/common/wireless_audio').glob('*.[ch]'))
sources.update(Path('src/mfi_sap_session_helper').glob('*.[ch]'))
sources.update(Path('src/carplay_manager/usb/airplay').glob('*.[ch]'))
sources.update(Path(p) for p in ('src/common/mfi/mfi_backend.c','src/common/mfi/mfi_backend.h','src/carplay_manager/dnssd/abi.h',
    'src/common/mfi/mfi_helper_protocol.h','src/common/async_log.c','src/common/async_log.h',
    'scripts/build_wired_sap_session.sh','tests/wired_sap_link_probe.c','src/common/crypto/crypto_primitives.c',
    'src/common/crypto/crypto_primitives.h','src/carplay_manager/airplay/http.c',
    'src/carplay_manager/airplay/http.h','src/carplay_manager/airplay/plist.c',
    'src/carplay_manager/airplay/plist.h','src/carplay_manager/airplay/clock.h','src/carplay_manager/airplay/clock.c','src/common/utf8.h','third_party/monocypher/monocypher.c',
    'third_party/monocypher/monocypher.h','third_party/monocypher/monocypher-ed25519.c',
    'third_party/monocypher/monocypher-ed25519.h'))
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
manifest={'status':'offline-preparation-not-installed','files':{name:digest(out/name) for name in files},
          'sources':{str(p):digest(p) for p in sorted(sources)}}
(out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print('Wired SAP QNX development artifacts verified; not an install bundle or full project rebuild')
PY

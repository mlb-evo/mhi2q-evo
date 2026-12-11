#!/bin/sh
# Shared AirPlay library and compiler dependency boundaries; host only.
set -eu
cd "${0%/*}/.."
python3 -m unittest tests.airplay_boundary_test
python3 tests/pair_store_identity_test.py
work=$(mktemp -d "${TMPDIR:-/tmp}/airplay-library.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Isrc/carplay_manager -Isrc/common -Ithird_party/mbedtls/include \
    -DMBEDTLS_CONFIG_FILE='"airplay/pairing/pair_mbedtls_config.h"' \
    tests/airplay_library_test.c $(cat src/carplay_manager/airplay/sources.list) \
    third_party/mbedtls/library/bignum.c third_party/mbedtls/library/bignum_core.c \
    third_party/mbedtls/library/constant_time.c third_party/mbedtls/library/platform_util.c \
    src/common/crypto/crypto_primitives.c third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c -o "$work/library"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/airplay_setup_test.c src/carplay_manager/airplay/setup.c \
    src/carplay_manager/airplay/plist.c -o "$work/setup"
"$work/setup"
"$work/library"
echo 'Shared AirPlay library: dependency boundaries and literal HTTP/plist/NTP/record vectors PASS'

${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_video_test.c src/carplay_manager/session/video.c \
    src/carplay_manager/airplay/clock.c src/common/async_log.c -o "$work/session-video"
"$work/session-video"
echo 'Shared session video engine: open, rollback, wipe, detached EOF/deadline PASS'

${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_audio_close_test.c src/carplay_manager/session/audio.c \
    src/carplay_manager/audio_helper.c \
    src/common/wireless_audio/audio_ipc.c src/common/async_log.c \
    third_party/monocypher/monocypher.c -o "$work/session-audio-close"
"$work/session-audio-close"
echo 'Shared session audio lane close: focus release rule and helper close state PASS'

${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_phase_test.c src/carplay_manager/session/phase.c \
    src/carplay_manager/session/request.c src/carplay_manager/session/parameter.c \
    src/carplay_manager/airplay/http.c src/carplay_manager/airplay/plist.c src/common/async_log.c \
    -o "$work/session-phase"
"$work/session-phase"
echo 'Shared session phase machine: transitions, predicates and admission table PASS'

${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_buffered_setup_test.c src/carplay_manager/session/buffered_setup.c \
    src/carplay_manager/airplay/setup.c src/carplay_manager/airplay/plist.c \
    src/common/async_log.c -o "$work/session-buffered-setup"
"$work/session-buffered-setup"

${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_engine_test.c src/carplay_manager/session/engine.c \
    src/carplay_manager/session/audio.c src/carplay_manager/audio_helper.c \
    src/common/wireless_audio/audio_ipc.c \
    src/carplay_manager/session/channel.c src/carplay_manager/session/io.c \
    src/carplay_manager/airplay/control_records.c third_party/monocypher/monocypher.c \
    src/common/crypto/crypto_primitives.c third_party/monocypher/monocypher-ed25519.c \
    src/carplay_manager/session/session.c src/carplay_manager/session/streams.c \
    src/carplay_manager/session/lifetime.c src/carplay_manager/session/phase.c \
    src/carplay_manager/session/request.c src/carplay_manager/session/parameter.c \
    src/carplay_manager/session/command.c src/carplay_manager/session/feedback.c \
    src/carplay_manager/profile/info.c \
    src/carplay_manager/session/hmi.c src/carplay_manager/session/video.c \
    src/carplay_manager/session/profile.c src/carplay_manager/profile/modes.c \
    src/carplay_manager/profile/screen_commands.c src/carplay_manager/session/event.c \
    src/common/carplay_video/receiver_ipc.c src/carplay_manager/airplay/plist.c \
    src/carplay_manager/airplay/setup.c src/carplay_manager/airplay/http.c \
    src/carplay_manager/airplay/clock.c src/common/async_log.c -o "$work/session-engine"
"$work/session-engine"
echo 'Shared session engine: routing, admission, RECORD/TEARDOWN/feedback/command, stream SETUP batch, event scheduler PASS'

${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_command_test.c src/carplay_manager/session/command.c \
    src/carplay_manager/session/parameter.c src/carplay_manager/profile/info.c \
    src/carplay_manager/profile/modes.c src/carplay_manager/airplay/plist.c \
    src/carplay_manager/session/request.c src/carplay_manager/airplay/http.c \
    src/common/async_log.c -o "$work/session-command"
"$work/session-command"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_event_test.c src/carplay_manager/session/event.c -o "$work/session-event"
"$work/session-event"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_hmi_test.c src/carplay_manager/session/hmi.c \
    src/carplay_manager/profile/modes.c src/carplay_manager/airplay/plist.c -o "$work/session-hmi"
"$work/session-hmi"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_request_test.c src/carplay_manager/session/request.c \
    src/carplay_manager/session/parameter.c src/carplay_manager/airplay/http.c \
    src/carplay_manager/airplay/plist.c src/common/async_log.c -o "$work/session-request"
"$work/session-request"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_io_test.c src/carplay_manager/session/io.c \
    third_party/monocypher/monocypher.c -o "$work/session-io"
"$work/session-io"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_feedback_test.c src/carplay_manager/session/feedback.c \
    src/carplay_manager/airplay/clock.c src/carplay_manager/airplay/plist.c -o "$work/session-feedback"
"$work/session-feedback"
echo 'Shared session commands/events/feedback: independent literal vectors PASS'

${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_streams_test.c src/carplay_manager/session/streams.c \
    src/carplay_manager/airplay/setup.c src/carplay_manager/airplay/plist.c src/common/async_log.c \
    -o "$work/session-streams"
"$work/session-streams"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/session_lifetime_test.c src/carplay_manager/session/lifetime.c src/carplay_manager/session/phase.c -o "$work/session-lifetime"
"$work/session-lifetime"
echo 'Shared SETUP/TEARDOWN/RECORD: literal selectors, batch/rollback and lifetime traces PASS'

${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Isrc/carplay_manager -Isrc/common -Ithird_party/mbedtls/include \
    -DMBEDTLS_CONFIG_FILE='"airplay/pairing/pair_mbedtls_config.h"' \
    tests/video_settings_test.c src/carplay_manager/airplay/video_settings.c \
    src/carplay_manager/airplay/settings_packages.c \
    src/carplay_manager/airplay/control_records.c src/common/crypto/crypto_primitives.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    third_party/mbedtls/library/bignum.c third_party/mbedtls/library/bignum_core.c \
    third_party/mbedtls/library/constant_time.c third_party/mbedtls/library/platform_util.c \
    -o "$work/video-settings"
"$work/video-settings"
echo 'Video settings: independent encrypted vectors, fragmentation, sequence echo and rejection PASS'

${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/settings_packages_test.c src/carplay_manager/airplay/settings_packages.c \
    -o "$work/settings-packages"
"$work/settings-packages"
echo 'Settings packages: literal sync/rply, fragmented body, 8 MiB bound and output refusal PASS'

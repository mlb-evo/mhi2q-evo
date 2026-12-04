#!/bin/sh
# Offline object/ABI/link verification only. No production hook or install bundle.
set -eu
cd "${0%/*}/.."
mkdir -p build/si-wireless-check
python3 scripts/generate_si_managed_profile.py deploy/unified_manager/smartphone_integrator.json build/si-wireless-check/p5092_managed_profile.h
python3 scripts/generate_si_records_fingerprint.py \
    local_logs/wireless-mediaconnector/files/eso/bin/apps/smartphone_integrator \
    build/si-wireless-check/p5092_records_fingerprint.h
python3 scripts/generate_si_intercepts_fingerprint.py \
    local_logs/wireless-mediaconnector/files/eso/bin/apps/smartphone_integrator \
    build/si-wireless-check/p5092_intercepts_fingerprint.h
python3 scripts/generate_si_support_fingerprint.py \
    local_logs/wireless-mediaconnector/files/eso/bin/apps/smartphone_integrator \
    local_logs/p5092-comm-libraries.hg55x9j0/files/lib/libutil.so \
    build/si-wireless-check/p5092_support_fingerprint.h
python3 scripts/generate_si_child_fingerprint.py \
    local_logs/wireless-mediaconnector/files/eso/bin/apps/smartphone_integrator \
    build/si-wireless-check/p5092_child_fingerprint.h
python3 scripts/generate_si_owner_fingerprint.py \
    local_logs/wireless-mediaconnector/files/eso/bin/apps/smartphone_integrator \
    build/si-wireless-check/p5092_owner_fingerprint.h
python3 scripts/generate_si_runtime_fingerprint.py \
    local_logs/wireless-mediaconnector/files/eso/bin/apps/smartphone_integrator \
    local_logs/p5092-comm-libraries.hg55x9j0/files/lib/libutil.so \
    local_logs/p5092-comm-libraries.hg55x9j0/files/lib/libcomm.so \
    build/si-wireless-check/p5092_runtime_fingerprint.h
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/si-wireless-check":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -fPIC -marm \
    -c src/common/carplay_session_descriptor.c -o /out/session-descriptor.o
for unit in carplay_session_channel local_peer local_process carplay_bt_bootstrap carplay_bt_channel; do
    arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -O2 -Wall -Wextra -Werror -fPIC -marm \
        -c src/common/$unit.c -o /out/$unit.o
done
for unit in runtime bt_bootstrap bt_discovery managed_profile arm_intercepts p5092_intercepts p5092_support wireless_payload p5092_owner callback_gate child_session child_transport child_timer child_reply child_native_lifetime child_registration child_lifecycle p5092_child p5092_child_registration native_queue native_strings dispatch_boundary p5092_md5 p5092_identity canonical_identity records p5092_records; do
    arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -fPIC \
        -I/out -c src/hook_smartphone_integrator/$unit.c -o /out/$unit.o
done
# Complete session actor with actual registration/transport implementations.
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -fPIC \
    -c src/common/async_log.c -o /out/actor-async-log.o
arm-unknown-nto-qnx6.5.0eabi-gcc -shared /out/child_session.o /out/child_transport.o \
    /out/child_lifecycle.o /out/child_registration.o /out/child_reply.o \
    /out/child_native_lifetime.o /out/native_queue.o /out/callback_gate.o \
    /out/carplay_session_channel.o /out/carplay_bt_bootstrap.o /out/local_peer.o /out/session-descriptor.o /out/actor-async-log.o \
    -Wl,-z,defs -lsocket -lc -o /out/child-session-link-check.so
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 \
    -DMBEDTLS_CONFIG_FILE=\"airplay/pairing/pair_mbedtls_config.h\" \
    -Isrc/carplay_manager -Isrc/common -Ithird_party/mbedtls/include \
    -c src/carplay_manager/wlan/receiver.c -o /out/wireless_receiver_core.o
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    -O2 -std=c99 -Wall -Wextra -Werror -fPIC -marm src/carplay_manager/dsicarplay/native_unicode.c \
    -o /out/unicode-abi-oracle.so
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -fPIC -marm \
    -c tests/si_child_native_arm_oracle.c -o /out/child-native-arm-oracle.o
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    /out/child-native-arm-oracle.o /out/p5092_child.o /out/session-descriptor.o /out/child_lifecycle.o /out/callback_gate.o \
    /out/p5092_owner.o /out/records.o /out/p5092_records.o \
    -o /out/child-native-abi-oracle.so
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -fPIC -marm \
    -c tests/si_child_reply_arm_oracle.c -o /out/child-reply-arm-oracle.o
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    /out/child-reply-arm-oracle.o /out/child_reply.o /out/callback_gate.o \
    -o /out/child-reply-abi-oracle.so
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -fPIC -marm \
    -c tests/si_child_native_lifetime_arm_oracle.c -o /out/child-lifetime-arm-oracle.o
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    /out/child-lifetime-arm-oracle.o /out/child_native_lifetime.o \
    -o /out/child-lifetime-abi-oracle.so
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -fPIC -marm \
    -c tests/si_child_registration_arm_oracle.c -o /out/child-registration-arm-oracle.o
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    /out/child-registration-arm-oracle.o /out/child_registration.o /out/child_reply.o \
    /out/child_native_lifetime.o /out/native_queue.o /out/callback_gate.o \
    -o /out/child-registration-abi-oracle.so
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -marm -std=c99 -Wall -Wextra -Werror -fPIC \
    tests/si_child_binding_arm_oracle.c /out/p5092_child_registration.o \
    -o /out/child-binding-abi-oracle.so
# A separate uninstalled ELF for the offline ABI oracle, never a runtime hook.
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    /out/records.o /out/p5092_records.o /out/dispatch_boundary.o -o /out/records-abi-oracle.so
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -fPIC \
    -c tests/si_wireless_canonical_arm_oracle.c -o /out/canonical-arm-oracle.o
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    /out/canonical-arm-oracle.o /out/canonical_identity.o /out/p5092_identity.o \
    /out/p5092_md5.o -o /out/canonical-abi-oracle.so
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    /out/arm_intercepts.o -o /out/intercepts-abi-oracle.so
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    /out/p5092_support.o -o /out/support-abi-oracle.so
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    /out/p5092_owner.o /out/p5092_records.o /out/records.o -o /out/owner-abi-oracle.so
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    /out/wireless_payload.o -o /out/payload-abi-oracle.so
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -fPIC -marm \
    -c tests/si_runtime_child_arm_oracle.c -o /out/runtime-child-fixture.o
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -fPIC -marm \
    -DSI_RUNTIME_ORACLE -I/out -c src/hook_smartphone_integrator/runtime.c -o /out/runtime-oracle.o
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    /out/runtime-child-fixture.o /out/runtime-oracle.o /out/bt_discovery.o /out/bt_bootstrap.o /out/local_process.o /out/carplay_bt_bootstrap.o /out/carplay_bt_channel.o /out/managed_profile.o /out/child_session.o /out/child_transport.o /out/child_registration.o /out/child_reply.o /out/child_native_lifetime.o /out/p5092_child_registration.o /out/carplay_session_channel.o /out/local_peer.o /out/arm_intercepts.o /out/p5092_intercepts.o /out/p5092_support.o \
    /out/wireless_payload.o /out/p5092_owner.o /out/callback_gate.o /out/child_timer.o /out/child_lifecycle.o /out/p5092_child.o /out/session-descriptor.o \
    /out/native_queue.o /out/native_strings.o \
    /out/dispatch_boundary.o /out/p5092_md5.o /out/p5092_identity.o \
    /out/canonical_identity.o /out/records.o /out/p5092_records.o \
    -o /out/runtime-abi-oracle.so
# Link the actual runtime too: oracle ELFs intentionally permit OS boundaries,
# while production dependencies must all resolve against the QNX libraries.
arm-unknown-nto-qnx6.5.0eabi-gcc -shared /out/runtime.o /out/bt_discovery.o /out/bt_bootstrap.o /out/local_process.o /out/carplay_bt_bootstrap.o /out/carplay_bt_channel.o /out/managed_profile.o /out/arm_intercepts.o \
    /out/p5092_intercepts.o /out/p5092_support.o /out/wireless_payload.o \
    /out/p5092_owner.o /out/callback_gate.o /out/child_session.o \
    /out/child_transport.o /out/child_timer.o /out/child_reply.o /out/child_native_lifetime.o \
    /out/child_registration.o /out/child_lifecycle.o /out/p5092_child.o \
    /out/p5092_child_registration.o /out/native_queue.o /out/native_strings.o /out/dispatch_boundary.o /out/p5092_md5.o \
    /out/p5092_identity.o /out/canonical_identity.o /out/records.o /out/p5092_records.o \
    /out/carplay_session_channel.o /out/local_peer.o /out/session-descriptor.o \
    /out/actor-async-log.o -Wl,-z,defs -lsocket -lc \
    -o /out/runtime-link-check.so
sources=""
for unit in runtime bt_bootstrap bt_discovery managed_profile arm_intercepts p5092_intercepts p5092_support wireless_payload p5092_owner callback_gate child_session child_transport child_registration child_reply child_native_lifetime child_timer child_lifecycle p5092_child p5092_child_registration native_queue native_strings dispatch_boundary p5092_md5 p5092_identity canonical_identity records p5092_records; do
    sources="$sources src/hook_smartphone_integrator/$unit.c"
done
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -Wl,-Ttext=0x1000000 \
    -std=c99 -Wall -Wextra -Werror -O2 -fPIC -marm -DSI_RUNTIME_ORACLE -I/out \
    $sources tests/si_runtime_child_arm_oracle.c src/common/local_process.c src/common/carplay_bt_bootstrap.c src/common/carplay_bt_channel.c src/common/carplay_session_channel.c src/common/local_peer.c src/common/carplay_session_descriptor.c -o /out/runtime-optimized-abi-oracle.so
'
echo 'QNX/ARM SI components: PASS (objects and verification modules; no install bundle)'

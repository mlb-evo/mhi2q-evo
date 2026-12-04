#!/bin/sh
# Local sanitizer tests. Unix sockets only; no HU, SSH/SCP or firmware execution.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/si-wireless-test.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/si_wireless_identity_test.c -o "$work/identity"
"$work/identity"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    tests/si_wireless_native_queue_test.c src/hook_smartphone_integrator/native_queue.c \
    -o "$work/native-queue"
"$work/native-queue"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/si_wireless_md5_test.c src/hook_smartphone_integrator/p5092_md5.c \
    -o "$work/md5"
"$work/md5"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/si_wireless_usb_gate_test.c src/hook_smartphone_integrator/p5092_identity.c \
    -o "$work/usb-gate"
"$work/usb-gate"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    tests/si_wireless_records_test.c src/hook_smartphone_integrator/records.c \
    -o "$work/records"
"$work/records"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    tests/si_wireless_canonical_identity_test.c \
    src/hook_smartphone_integrator/canonical_identity.c \
    src/hook_smartphone_integrator/p5092_identity.c src/hook_smartphone_integrator/p5092_md5.c \
    -o "$work/canonical-identity"
"$work/canonical-identity"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    tests/si_wireless_dispatch_boundary_test.c src/hook_smartphone_integrator/dispatch_boundary.c \
    -o "$work/dispatch-boundary"
"$work/dispatch-boundary"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/si_wireless_native_strings_test.c src/hook_smartphone_integrator/native_strings.c \
    -o "$work/native-strings"
"$work/native-strings"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/si_wireless_arm_intercepts_test.c src/hook_smartphone_integrator/arm_intercepts.c \
    -o "$work/arm-intercepts"
"$work/arm-intercepts"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    tests/si_wireless_callback_gate_test.c src/hook_smartphone_integrator/callback_gate.c \
    -o "$work/callback-gate"
"$work/callback-gate"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    tests/si_child_callback_test.c src/hook_smartphone_integrator/callback_gate.c \
    -o "$work/child-callback"
"$work/child-callback"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    tests/si_child_timer_test.c src/hook_smartphone_integrator/child_timer.c \
    src/hook_smartphone_integrator/callback_gate.c src/common/async_log.c -o "$work/child-timer"
"$work/child-timer"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    tests/si_child_reply_test.c src/hook_smartphone_integrator/child_reply.c \
    src/hook_smartphone_integrator/callback_gate.c src/common/async_log.c -o "$work/child-reply"
"$work/child-reply"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    tests/si_child_native_lifetime_test.c src/hook_smartphone_integrator/child_native_lifetime.c \
    src/common/async_log.c -o "$work/child-native-lifetime"
"$work/child-native-lifetime"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    tests/si_child_lifecycle_test.c src/hook_smartphone_integrator/child_lifecycle.c \
    src/hook_smartphone_integrator/callback_gate.c src/common/async_log.c -o "$work/child-lifecycle"
"$work/child-lifecycle"
echo 'SI wireless native gates, records and child core: PASS (host core only)'

sh scripts/test_si_child_transport.sh
sh scripts/test_si_child_session.sh

${CC:-cc} -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
    tests/si_child_control_test.c src/hook_smartphone_integrator/callback_gate.c -o "$work/child-control"
"$work/child-control"
python3 -m unittest tests.si_managed_profile_test

sh scripts/test_si_bt_bootstrap.sh

sh scripts/test_si_bt_discovery.sh

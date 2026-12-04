#!/bin/sh
# Local synthetic files and sockets, never a head-unit connection.
set -eu
cd "${0%/*}/.."
task_name_test=$(mktemp "${TMPDIR:-/tmp}/bt-peer-name.XXXXXXXX")
trap 'rm -f "$task_name_test"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/bt_peer_name_test.c -o "$task_name_test"
"$task_name_test"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/bt_remote_name_test.c -o "$task_name_test"
"$task_name_test"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/wireless_instance_test.c -o "$task_name_test"
"$task_name_test"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Dfcntl=cp_positive_fcntl tests/wireless_instance_test.c tests/positive_fcntl_shim.c \
    -o "$task_name_test"
"$task_name_test"
python3 tests/bt_remote_name_worker_test.py
python3 tests/bt_native_start_gate_test.py
python3 tests/bt_bootstrap_prepare_test.py
WIRELESS_HOST_SOURCE=tests/wireless_si_receiver_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/si-receiver-host-test
build/wireless-receiver/si-receiver-host-test
echo 'Receiver native SI identity/ready gates: PASS (host only)'

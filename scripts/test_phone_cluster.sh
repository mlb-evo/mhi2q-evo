#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/phone-cluster.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror \
    -fsanitize=address,undefined -g tests/phone_cluster_test.c \
    src/carplay_manager/telephony/phone_lists.c src/common/async_log.c -lpthread -o "$work/phone"
"$work/phone"

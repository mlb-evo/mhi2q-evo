#!/bin/sh
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/cm-shared-services.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
    tests/carplay_manager_shared_services_test.c src/carplay_manager/shared_services.c \
    src/common/async_log.c -o "$work/shared-services"
"$work/shared-services"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
    tests/wired_runtime_test.c src/carplay_manager/session/phase.c src/common/async_log.c \
    -o "$work/wired-runtime"
"$work/wired-runtime"

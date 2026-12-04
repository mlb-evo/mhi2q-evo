#!/bin/sh
# Local kernel peer credentials, parent/child UNIX connection, no HU.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/peer-identity.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/local_peer_test.c src/common/local_peer.c -o "$work/local-peer"
"$work/local-peer"

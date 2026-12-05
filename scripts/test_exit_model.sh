#!/bin/sh
# Host check of the ExitView model and record builder ports against saved native results; no HU.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/exit-model.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/exit_model_dump.c src/common/navigation/exit_model.c -o "$work/dump"
python3 tests/exit_model_fixture_test.py "$work/dump"
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined tests/exit_records_dump.c \
    src/common/navigation/exit_records.c src/common/navigation/exit_model.c -o "$work/records"
python3 tests/exit_records_fixture_test.py "$work/records"
# The same source must build as a QNX 6.5 ARMv7 C99 object.
docker run --rm --network none --platform=linux/amd64 -v "$PWD":/src:ro qnx65-armv7-toolchain:latest sh -c '
    set -eu
    export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
    export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
    arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -O2 -Wall -Wextra -Werror \
        -c /src/src/common/navigation/exit_model.c -o /tmp/exit_model.o
    arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -O2 -Wall -Wextra -Werror \
        -c /src/src/common/navigation/exit_records.c -o /tmp/exit_records.o
'
echo "exit model and records: native fixtures and QNX object OK"

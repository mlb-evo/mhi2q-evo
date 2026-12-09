#!/bin/bash
# Host C (ASan/UBSan) and Python test suites in the host-tests image, which
# carries every package they import. Run from the repository root:
#   scripts/test_host.sh                  # every host suite
#   scripts/test_host.sh test_airplay ... # selected suites
#   scripts/test_host.sh --list           # the default selection
# Suites that start Docker themselves (Java, QNX toolchain) and suites that
# need a firmware file argument run from the host as before.
set -uo pipefail
cd "$(dirname "$0")/.."

# Suites whose fixtures need a macOS framework (CommonCrypto oracle).
macos_only=" test_airplay_alt "
# A suite runs on the host when it, or a suite it calls, starts Docker,
# needs a firmware file argument or is macOS-only.
host_only() {
    local script=$1 called
    [[ "$macos_only" == *" $(basename "$script" .sh) "* ]] && return 0
    grep -qwE 'docker|usage:' "$script" && return 0
    for called in $(grep -oE 'scripts/test_[a-z0-9_]+\.sh' "$script" | sort -u); do
        [ "$called" != "$script" ] && [ -f "$called" ] && host_only "$called" && return 0
    done
    return 1
}
host_suites() {
    for script in scripts/test_*.sh; do
        name=$(basename "$script" .sh)
        [ "$name" = test_host ] && continue
        host_only "$script" && continue
        echo "$name"
    done
}

if [ "${1:-}" = --list ]; then
    host_suites
    exit 0
fi
if [ ! -f /.dockerenv ]; then
    exec docker compose run --rm --user "$(id -u):$(id -g)" host-tests scripts/test_host.sh "$@"
fi

# In the container build/ is the host's build/linux (compose.yaml).
export HOME=${HOME:-/tmp}
[ -w "$HOME" ] || export HOME=/tmp
logs=build/host-tests
mkdir -p "$logs"
if [ $# -gt 0 ]; then
    suites=("$@")
else
    mapfile -t suites < <(host_suites)
fi
failed=()
for suite in "${suites[@]}"; do
    suite=$(basename "$suite" .sh)
    started=$SECONDS
    if bash "scripts/$suite.sh" > "$logs/$suite.log" 2>&1; then
        echo "PASS $suite ($((SECONDS - started)) s)"
    else
        echo "FAIL $suite ($((SECONDS - started)) s): build/linux/host-tests/$suite.log"
        failed+=("$suite")
    fi
done
echo "host suites: $((${#suites[@]} - ${#failed[@]})) passed, ${#failed[@]} failed"
[ ${#failed[@]} -eq 0 ]

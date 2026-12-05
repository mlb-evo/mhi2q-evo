#!/bin/bash
# User-run deployment of the single supported native wireless SI package.
set -euo pipefail
usage() {
    cat <<'HELP'
Usage: ./scripts/deploy.sh install|collect|restore [--session PATH]

install  Install build/p5092-native-wireless, updating the verified current build in place.
collect  Collect logs from the retained installation session.
restore  Return the head unit to the factory state (stock PF: no SSH).
         Old retained sessions keep their original pre-install recovery contract.

Only collect/restore accept --session PATH. Without it, the current confirmed
installation is selected automatically. Install performs its own byte readback;
no preceding restore or separate readback command is needed. No build is performed.
The user runs this command; the agent never connects to MMI. Local recovery bundles must be retained.
HELP
}
[ "$#" != 0 ] || { usage; exit 0; }
case "$1" in
    -h|--help) [ "$#" = 1 ] || exit 2; usage; exit 0;;
    install|collect|restore) action=$1;;
    *) usage >&2; exit 2;;
esac
shift
session_path=
if [ "$#" != 0 ]; then
    [ "$action" != install ] && [ "$#" = 2 ] && [ "$1" = --session ] && [ -n "$2" ] || { usage >&2; exit 2; }
    session_path=$2
    case "$session_path" in /*) ;; *) session_path="$PWD/$session_path";; esac
fi
cd "${0%/*}/.."
if [ -n "$session_path" ]; then
    exec python3 scripts/native_wireless_deploy.py "$action" --session "$session_path"
fi
exec python3 scripts/native_wireless_deploy.py "$action"

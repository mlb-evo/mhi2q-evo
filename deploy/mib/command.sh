#!/bin/sh
# M.I.B. releases up to V3.7.1 run /mod/command.sh from "Run individual script";
# later releases run /mod/custom.sh from "Run Custom Script". FAT cannot hold a
# symlink, so this forwards to custom.sh. The M.I.B. launcher also sources
# /mod/command.sh while installing M.I.B. itself; $0 is then the launcher and
# this file does nothing.
case ${0##*/} in
    command.sh) exec /bin/sh "${0%/*}/custom.sh" "$@" ;;
esac

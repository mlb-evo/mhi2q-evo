#!/bin/sh
# M.I.B. -> Advanced Settings -> Run Custom Script runs /mod/custom.sh.
# Package uninstall: restore via the bundled mod/mhi2q-evo/mhi2q_evo_gem.sh.
case $0 in */*) D=${0%/*} ;; *) D=. ;; esac
exec /bin/sh "$D/mhi2q-evo/mhi2q_evo_gem.sh" restore

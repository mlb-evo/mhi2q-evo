#!/bin/sh
# Run from the uploaded bundle; install a complete file into an exclusive stage.
set -eu
umask 077
[ "$#" = 2 ] || [ "$#" = 3 ] || exit 2
source=$1
destination=$2
test -f "$source"
test ! -L "$source"
test ! -e "$destination"
test ! -L "$destination"
(set -C; : > "$destination")
if [ "$#" = 3 ]; then
    test -f "$3"
    test ! -L "$3"
    cp -p "$3" "$destination"
fi
cat "$source" > "$destination"

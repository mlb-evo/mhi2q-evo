#!/bin/sh
# Internal BT bootstrap component of the single native wireless SI package.
set -eu
cd "${0%/*}/.."
sh scripts/build_wireless_bundle.sh "$@"
# Use a fresh output to avoid retaining artifacts from the shadow profile.
rm -rf build/unified-manager-bootstrap
mkdir -p build/unified-manager-bootstrap
cp -R build/wireless-receiver/. build/unified-manager-bootstrap/
echo 'Unified BT bootstrap component: build/unified-manager-bootstrap; not an install bundle'

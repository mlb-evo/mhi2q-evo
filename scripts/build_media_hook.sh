#!/bin/sh
# Full-profile component. Never installs files or connects to a head unit.
set -eu
cd "${0%/*}/.."
PYTHONPATH="$PWD/build/host-python-deps${PYTHONPATH:+:$PYTHONPATH}"
export PYTHONPATH
python3 scripts/media_preload_bundle.py
sh scripts/check_p5092_media_hook_qnx.sh build/p5092-media-hook/media.input
sh scripts/check_p5092_entry_lookup_qnx.sh
python3 -m tools.firmware.emulate_p5092_entry_adapter \
    build/p5092-media-hook/media.input build/p5092-fileplayer-entry-lookup/adapter-oracle.so \
    > build/p5092-media-hook/adapter-verification.json
python3 -m tools.firmware.emulate_p5092_media_preload \
    build/p5092-media-hook/media.input build/p5092-media-hook/libcarplay_media.so \
    > build/p5092-media-hook/preload-verification.json
echo 'Media preload: reviewed configuration, QNX build and ARM verification PASS'

#!/bin/sh
# Link the actual unified executable sources; no deployment package/HU.
set -eu
cd "${0%/*}/.."
python3 scripts/prepare_dsicarplay.py
mkdir -p build/carplay-manager-research
# Reuse the production compiler block, excluding helper builds and packaging.
python3 - <<'PY'
from pathlib import Path
s=Path('scripts/build_carplay_manager.sh').read_text()
start=s.index('set -eu\nexport PATH=')
end=s.index('arm-unknown-nto-qnx6.5.0eabi-gcc', s.index('-o /out/carplay_manager'))
Path('build/carplay-manager-research/link-unified.sh').write_text(s[start:end])
PY
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/carplay-manager-research":/out \
    qnx65-armv7-toolchain:latest sh /out/link-unified.sh
echo 'Unified manager QNX/O2 executable link: PASS (not an install bundle)'

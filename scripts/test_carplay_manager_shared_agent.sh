#!/bin/sh
# Saved-file CRC/compiled ARM shared-Agent provider check; never connects to HU.
set -eu
cd "${0%/*}/.."
export PYTHONPATH="$PWD/build/firmware-python${PYTHONPATH:+:$PYTHONPATH}"
sh scripts/test_carplay_manager_native_events.sh
python3 tools/firmware/emulate_carplay_manager_agent.py \
    build/carplay-manager-research/native-events-oracle.so \
    local_logs/carplay-manager-baseline/p5092-carplay-manager-capture/framework.json.stock \
    local_logs/p5092-comm-libraries.hg55x9j0/files/lib \
    > build/carplay-manager-research/shared-agent-verification.json
cat build/carplay-manager-research/shared-agent-verification.json

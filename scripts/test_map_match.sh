#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/stock-map-match
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/map_match_test.c src/carplay_manager/navigation/map_match.c -lm \
    -o build/stock-map-match/map_match_test
build/stock-map-match/map_match_test
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/map_diagnostics_test.c -lm -o build/stock-map-match/map_diagnostics_test
build/stock-map-match/map_diagnostics_test
python3 tests/map_match_replay_test.py

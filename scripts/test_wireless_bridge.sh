#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/wireless-bridge.XXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    src/common/iap2/iap2_control_codec.c tests/iap2_control_codec_test.c \
    -o "$tmp/wireless-codec-test"
"$tmp/wireless-codec-test" > "$tmp/wireless-codec-vectors.txt"
python3 tests/iap2_control_codec_test.py "$tmp/wireless-codec-vectors.txt"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/bt_sdp_test.c src/common/async_log.c -o "$tmp/sdp-gate-test" -pthread
"$tmp/sdp-gate-test"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/bt_control_probe_test.c -o "$tmp/control-test"
"$tmp/control-test"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/bt_auth_protocol_test.c -o "$tmp/auth-test"
"$tmp/auth-test"
python3 - "$tmp" <<'PYIMAGE'
from pathlib import Path
import sys
b=Path('tests/bt_auth_backend_fixture.py').read_bytes()
# Minimal synthetic Identify frame; the runtime bundle uses its private wireless config.
(Path(sys.argv[1])/'bt_auth_identity_test.h').write_text('static const unsigned char auth_identity[] = {0x40,0x40,0,6,0x1d,1};\n')
(Path(sys.argv[1])/'bt_auth_helper_image.h').write_text('static const unsigned char auth_helper_image[] = {'+','.join(str(x) for x in b)+'};\n')
PYIMAGE
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -I"$tmp" tests/bt_auth_backend_test.c -o "$tmp/auth-backend-test"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -DBT_AUTH_MAP_TEST -I"$tmp" tests/bt_auth_backend_test.c -o "$tmp/auth-map-test"
"$tmp/auth-map-test"
python3 tests/bt_rfcomm_adapter_test.py
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/bt_connection_progress_test.c src/common/async_log.c -pthread -o "$tmp/progress-test"
"$tmp/progress-test"
"$tmp/auth-backend-test"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    src/common/iap2/iap2_identity.c tests/iap2_identity_test.c -o "$tmp/identity-test"
"$tmp/identity-test"
python3 tests/identity_profile_test.py
python3 tests/identity_provider_test.py
python3 tests/identity_source_capture_test.py
python3 tests/hu_remote_test.py
python3 tests/hu_deploy_transport_test.py
python3 tests/wifi_config_test.py
python3 tests/prepare_wireless_receiver_test.py
python3 tests/bt_wifi_config_test.py
python3 tests/bt_wifi_query_test.py
python3 tests/btstack_deploy_test.py
python3 tests/wireless_firewall_test.py
python3 tests/wireless_control_test.py

python3 tests/bt_bootstrap_bundle_test.py
python3 -m unittest tests.unified_manager_bundle_test tests.single_profile_install_test tests.native_wireless_recovery_test
python3 tests/bt_bootstrap_prepare_test.py
python3 tests/bt_native_start_gate_test.py
python3 tests/bt_remote_name_worker_test.py
python3 tests/bt_bootstrap_publish_test.py
sh scripts/test_bt_bootstrap_client.sh

python3 tests/bt_unified_start_gate_test.py

python3 tests/bt_transport_liveness_test.py
sh scripts/test_bt_phone_lifecycle.sh

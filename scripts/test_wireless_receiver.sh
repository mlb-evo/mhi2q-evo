 #!/bin/sh
# Host tests only. Python requires cryptography; socket tests use loopback only.
set -eu
cd "$(dirname "$0")/.."
sh scripts/test_airplay.sh
python=${PAIR_TEST_PYTHON:-python3}
PAIR_TEST_PYTHON="$python" sh scripts/test_wireless_srp.sh
PAIR_TEST_PYTHON="$python" sh scripts/test_wireless_screen.sh
PAIR_TEST_PYTHON="$python" sh scripts/test_wireless_audio.sh
PAIR_TEST_PYTHON="$python" sh scripts/test_wireless_audio_receiver.sh
sh scripts/test_iap2_phone.sh
sh scripts/test_iap2_network_session.sh
sh scripts/build_carplay_audio_service_host.sh build/wireless-media-test/helper-MOCK-DRIVER
sh scripts/build_wireless_receiver_host.sh
sh scripts/test_wireless_modes.sh
sh scripts/test_wireless_video_event.sh
sh scripts/test_wireless_control_idle.sh
sh scripts/test_wireless_connection_diagnostics.sh
sh scripts/test_wireless_teardown.sh
sh scripts/test_wireless_sap_job.sh
work=$(mktemp -d "${TMPDIR:-/tmp}/wireless-receiver-test.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined tests/wireless_lifetime_test.c -o "$work/lifetime"
"$work/lifetime"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/wireless_interface_test.c src/carplay_manager/airplay/plist.c -o "$work/interface"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/wireless_plist_writer_test.c src/carplay_manager/airplay/plist.c -o "$work/plist-writer"
"$work/plist-writer"
"$work/interface"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/bt_ap_address_test.c -o "$work/ap-address"
"$work/ap-address"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/iap2_carplay_control_test.c src/carplay_manager/iap2/iap2_subscriptions.c src/carplay_manager/telephony/phone_lists.c src/common/iap2/iap2_carplay_control.c \
    src/common/iap2/iap2_control_codec.c -o "$work/control"
"$work/control"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined tests/wireless_file_test.c -o "$work/files"
"$work/files"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined tests/wireless_rejection_test.c -o "$work/rejection"
"$work/rejection"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined tests/bt_connection_progress_test.c src/common/async_log.c -pthread -o "$work/progress"
"$work/progress"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined tests/wireless_net_observer_test.c -o "$work/network-observer"
"$work/network-observer"
sh scripts/test_wireless_mdns.sh
sh scripts/test_wireless_carplay_control.sh
python3 tests/wireless_receiver_probe_test.py
python3 tests/wireless_discovery_test.py
python3 tests/wireless_endpoint_check_test.py
python3 tests/wireless_firewall_test.py
python3 tests/wireless_audio_info_test.py
python3 tests/wireless_info_profile_test.py
"$python" tests/wireless_receiver_test.py build/wireless-receiver/receiver-host --mdns-loss
"$python" tests/wireless_receiver_test.py build/wireless-receiver/receiver-host --handoff
"$python" tests/wireless_receiver_test.py build/wireless-receiver/receiver-host --audio-roles
"$python" tests/wireless_receiver_test.py build/wireless-receiver/receiver-host --iap-no-cseq
"$python" tests/wireless_receiver_test.py build/wireless-receiver/receiver-host --iap-no-response --iap-late-response
WIRELESS_HOST_FIXED_PORTS=1 sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/receiver-host-fixed
"$python" tests/wireless_receiver_test.py build/wireless-receiver/receiver-host-fixed --fixed-ports

python3 tests/wireless_video_bundle_test.py

"$python" tests/wireless_receiver_test.py build/wireless-receiver/receiver-host --video
"$python" tests/wireless_receiver_test.py build/wireless-receiver/receiver-host --video --cluster
"$python" tests/wireless_receiver_test.py build/wireless-receiver/receiver-host --video --cluster --mixed-all
"$python" tests/wireless_receiver_test.py build/wireless-receiver/receiver-host --video --cluster --iap-no-response --iap-late-response

# Real automatic service: private inherited APV1, cipher continuity and restart.
"$python" tests/main_video_recovery_test.py
"$python" tests/video_service_receive_test.py

python3 tests/video_readiness_test.py

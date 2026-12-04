#!/bin/sh
# Host-only synthetic USB peer; never contacts the HU.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/carplay-manager-host
runtime_sources=$(cat tests/carplay_manager_runtime_sources.list)
manager_sources="$runtime_sources src/carplay_manager/usb/supervisor.c"
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/carplay_session_descriptor_test.c src/common/carplay_session_descriptor.c \
    -o build/carplay-manager-host/session_descriptor_test
build/carplay-manager-host/session_descriptor_test
cc -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g \
    tests/carplay_manager_startup_fixture.c $manager_sources src/common/carplay_session_descriptor.c src/common/async_log.c \
    -o build/carplay-manager-host/startup_fixture
python3 tests/carplay_manager_startup_test.py build/carplay-manager-host/startup_fixture
cc -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g \
    -Dfcntl=cm_test_fcntl tests/carplay_manager_startup_fixture.c $manager_sources \
    src/common/carplay_session_descriptor.c src/common/async_log.c tests/carplay_manager_fcntl_shim.c \
    -o build/carplay-manager-host/startup_positive_fcntl
python3 tests/carplay_manager_startup_test.py build/carplay-manager-host/startup_positive_fcntl
cc -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g \
    -DCM_QNX_TMP_METADATA=1 -Dlstat=cm_test_lstat -Dfstat=cm_test_fstat \
    -Dfcntl=cm_test_fcntl tests/carplay_manager_startup_fixture.c $manager_sources src/common/carplay_session_descriptor.c src/common/async_log.c \
    tests/carplay_manager_stat_shim.c tests/carplay_manager_fcntl_shim.c \
    -o build/carplay-manager-host/startup_qnx_metadata
CM_STARTUP_TEST_QNX_METADATA=1 python3 tests/carplay_manager_startup_test.py build/carplay-manager-host/startup_qnx_metadata
cc -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g \
    tests/carplay_manager_link_test.c src/carplay_manager/usb/iap2_link.c src/common/async_log.c \
    -o build/carplay-manager-host/link_test
build/carplay-manager-host/link_test
cc -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g \
    tests/carplay_manager_lifecycle_test.c $manager_sources src/common/carplay_session_descriptor.c src/common/async_log.c \
    -o build/carplay-manager-host/lifecycle_test
"$PWD/build/carplay-manager-host/lifecycle_test"
cc -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g \
    -Dfcntl=cm_test_fcntl tests/carplay_manager_lifecycle_test.c $manager_sources src/common/carplay_session_descriptor.c src/common/async_log.c \
    tests/carplay_manager_fcntl_shim.c -o build/carplay-manager-host/lifecycle_positive_fcntl
"$PWD/build/carplay-manager-host/lifecycle_positive_fcntl"
cc -std=c99 -Wall -Wextra -Werror -pthread \
    src/carplay_manager/carplay_manager.c src/carplay_manager/smartphone_native.c \
    tests/carplay_manager_host_services.c $manager_sources \
    src/carplay_manager/usb/iap2_link.c src/carplay_manager/usb/worker.c \
    src/carplay_manager/usb/iap2_identity.c src/carplay_manager/usb/identity_child.c \
    src/common/iap2/iap2_identity.c src/carplay_manager/iap2/iap2_vehicle.c src/carplay_manager/mfi_auth_job.c src/common/carplay_session_descriptor.c src/common/async_log.c \
    -o build/carplay-manager-host/carplay_manager
python3 tests/carplay_manager_worker_test.py build/carplay-manager-host/carplay_manager
python3 tests/carplay_manager_session_test.py build/carplay-manager-host/carplay_manager
cc -std=c99 -Wall -Wextra -Werror -pthread -Dfcntl=cm_test_fcntl \
    src/carplay_manager/carplay_manager.c src/carplay_manager/smartphone_native.c \
    tests/carplay_manager_host_services.c $manager_sources \
    src/carplay_manager/usb/iap2_link.c src/carplay_manager/usb/worker.c \
    src/carplay_manager/usb/iap2_identity.c src/carplay_manager/usb/identity_child.c \
    src/common/iap2/iap2_identity.c src/carplay_manager/iap2/iap2_vehicle.c src/carplay_manager/mfi_auth_job.c src/common/carplay_session_descriptor.c src/common/async_log.c \
    tests/carplay_manager_fcntl_shim.c -o build/carplay-manager-host/positive_fcntl
python3 tests/carplay_manager_worker_test.py build/carplay-manager-host/positive_fcntl
python3 tests/carplay_manager_session_test.py build/carplay-manager-host/positive_fcntl
cc -std=c99 -Wall -Wextra -Werror -pthread -DCM_QNX_TMP_METADATA=1 \
    -Dlstat=cm_test_lstat -Dfstat=cm_test_fstat -Dfcntl=cm_test_fcntl \
    src/carplay_manager/carplay_manager.c src/carplay_manager/smartphone_native.c \
    tests/carplay_manager_host_services.c $manager_sources \
    src/carplay_manager/usb/iap2_link.c src/carplay_manager/usb/worker.c \
    src/carplay_manager/usb/iap2_identity.c src/carplay_manager/usb/identity_child.c \
    src/common/iap2/iap2_identity.c src/carplay_manager/iap2/iap2_vehicle.c src/carplay_manager/mfi_auth_job.c src/common/carplay_session_descriptor.c src/common/async_log.c \
    tests/carplay_manager_fcntl_shim.c tests/carplay_manager_stat_shim.c \
    -o build/carplay-manager-host/qnx_metadata
python3 tests/carplay_manager_session_test.py build/carplay-manager-host/qnx_metadata

cc -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g \
    -include tests/carplay_manager_native_spawn_shim.h \
    tests/carplay_manager_lifecycle_test.c $manager_sources src/common/carplay_session_descriptor.c src/common/async_log.c \
    -o build/carplay-manager-host/lifecycle_native_map
"$PWD/build/carplay-manager-host/lifecycle_native_map"

cc -std=c99 -Wall -Wextra -Werror -pthread \
    -include tests/carplay_manager_native_spawn_shim.h \
    src/carplay_manager/carplay_manager.c src/carplay_manager/smartphone_native.c \
    tests/carplay_manager_host_services.c $manager_sources \
    src/carplay_manager/usb/iap2_link.c src/carplay_manager/usb/worker.c \
    src/carplay_manager/usb/iap2_identity.c src/carplay_manager/usb/identity_child.c \
    src/common/iap2/iap2_identity.c src/carplay_manager/iap2/iap2_vehicle.c src/carplay_manager/mfi_auth_job.c src/common/carplay_session_descriptor.c src/common/async_log.c \
    -o build/carplay-manager-host/native_helpers
python3 tests/carplay_manager_session_test.py build/carplay-manager-host/native_helpers

cc -std=c99 -Wall -Wextra -Werror -pthread \
    -include tests/carplay_manager_native_spawn_shim.h \
    tests/carplay_manager_restart_fixture.c $runtime_sources src/carplay_manager/usb/iap2_link.c \
    src/carplay_manager/usb/worker.c src/carplay_manager/usb/iap2_identity.c \
    src/carplay_manager/usb/identity_child.c src/common/iap2/iap2_identity.c src/carplay_manager/iap2/iap2_vehicle.c \
    src/carplay_manager/mfi_auth_job.c src/common/carplay_session_descriptor.c src/common/async_log.c \
    -o build/carplay-manager-host/restart_fixture
python3 tests/carplay_manager_restart_test.py build/carplay-manager-host/restart_fixture

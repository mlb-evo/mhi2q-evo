"""Run native RFCOMM adapter with explicit wireless application/OS boundaries."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / 'src/hook_btstack/bt_rfcomm.c').read_text()
# Keep production native buffers, admission, callback, send and cleanup bodies.
# Application publishing/helpers are separate tests, not alternate build modes.
prefix = source[:source.index('#include "bt_auth_backend.h"')]
prefix = prefix.replace(', *rf_retained', '').replace('static unsigned rf_generation_count;\n', '')
start = source.index('int bt_auth_prepare(void)')
end = source.index('/* Called with SDK mutex held, only after the previous worker', start)
# Include exact production bodies; stubs below represent unrelated application IO.
boundaries = r'''
#include "bt_auth_backend.h"
#include "bt_rfcomm_link_state.h"
#include "bt_iap2_identity.h"
static unsigned char rf_local_address[6];
static unsigned rf_identity_runtime;
static uint64_t rf_auth_success_at;
static struct iap2_carplay_state bw_control;
static unsigned bw_bootstrap_ready = 1, bw_gate_ready, bw_info_bt_match;
static uint64_t bw_link_generation;
static struct bt_bootstrap_client bw_bootstrap_client;
static unsigned bw_manager_gate;
static uint64_t bw_manager_ready_at;
#ifndef BT_START_TRACE_TEST
static uint64_t bw_start_generation, bw_start_tx_generation[IAP2_BT_LINK_TX];
static uint64_t bw_start_wait_generation;
static unsigned bw_start_wait_slot;
#endif
int bt_cm_session_current(void) { return 1; }
static unsigned bt_wireless_runtime_build_identity(unsigned char *out, unsigned cap,
                                                  const unsigned char *address) {
    return bt_iap2_build_identity(out, cap, auth_identity, sizeof(auth_identity), address);
}
static void bt_wireless_runtime_message(struct iap2_bt_link *p, unsigned id,
                                        const unsigned char *data, unsigned n) {
    (void)p; (void)id; (void)data; (void)n;
}
static void bt_wireless_runtime_tick(struct iap2_bt_link *p) { (void)p; }
static void bt_wireless_runtime_poll(FILE *out) { (void)out; }
static void bt_wireless_runtime_report(FILE *out) { (void)out; }
static void bt_wireless_runtime_splash_close(void) {}
'''
with tempfile.TemporaryDirectory(prefix='bt-native-adapter-') as name:
    work = Path(name)
    helper = (ROOT / 'tests/bt_auth_backend_fixture.py').read_bytes()
    (work / 'bt_auth_helper_image.h').write_text('static const unsigned char auth_helper_image[] = {' + ','.join(map(str, helper)) + '};\n')
    (work / 'bt_auth_identity_test.h').write_text('static const unsigned char auth_identity[] = {0x40,0x40,0,6,0x1d,1};\n')
    cancel = source[source.index('void bt_rfcomm_cancel_generation('):source.index('void bt_rfcomm_finish_generation(')]
    header = prefix + '\n#include "bt_auth_identity_test.h"\n' + boundaries + source[start:end] + cancel
    (work / 'bt_rfcomm_adapter_under_test.h').write_text(header)
    for trace in (False, True):
        command = [os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                   '-g', '-fsanitize=address,undefined', '-pthread', '-I' + str(work),
                   '-I' + str(ROOT / 'src/hook_btstack')]
        if trace:
            command += ['-DBT_START_TRACE_TEST']
        command += [str(ROOT / 'tests/bt_rfcomm_test.c'),
                    str(ROOT / 'src/common/async_log.c'),
                    str(ROOT / 'src/common/iap2/iap2_carplay_control.c'),
                    str(ROOT / 'src/common/iap2/iap2_control_codec.c'),
                    str(ROOT / 'src/hook_btstack/bt_bootstrap_client.c'),
                    str(ROOT / 'src/common/carplay_bt_bootstrap.c'),
                    str(ROOT / 'src/common/carplay_bt_channel.c'),
                    str(ROOT / 'src/common/local_peer.c'), str(ROOT / 'src/common/local_process.c'),
                    '-o', str(work / 'test')]
        subprocess.run(command, check=True)
        subprocess.run([str(work / 'test')], check=True)

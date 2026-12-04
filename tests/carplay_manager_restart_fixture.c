/* Actual supervisor and USB workers; only the firmware provider is replaced.
 * Runtime test paths live in the host environment, not production config. */
#include "../src/carplay_manager/carplay_manager.h"
#include <stdlib.h>
#include <assert.h>
#undef CM_USB_ENDPOINT
#undef CM_IDENTITY_HELPER
#undef CM_AUTH_HELPER
#undef CM_LOG_PATH
#define CM_USB_ENDPOINT getenv("CM_RESTART_ENDPOINT")
#define CM_IDENTITY_HELPER getenv("CM_RESTART_IDENTITY")
#define CM_AUTH_HELPER getenv("CM_RESTART_AUTH")
#define CM_LOG_PATH getenv("CM_RESTART_LOG")
#define main cm_restart_application_main
#include "../src/carplay_manager/carplay_manager.c"
#undef main
#include "../src/carplay_manager/usb/supervisor.c"
#include "carplay_manager_service_fixture.h"
static int fixture_services_start(struct cm_manager *m) {
    m->epoch = 1;
    m->setup = 1;
    return 1;
}
static void fixture_services_stop(struct cm_manager *m) {
    (void)m;
}
void cm_native_state(struct cm_manager *m, unsigned epoch, enum cm_service_state state) {
    if (state == CM_SETUP_COMPLETED)
        assert(m->session_ready);
    if (state == CM_STOPPED || state == CM_ERROR || state == CM_TEARDOWN_COMPLETE)
        assert(!m->session_ready);
    cp_log_printf("restart_fixture=state epoch=%u value=%u\n", epoch, (unsigned)state);
}
int main(int argc, char **argv) {
    return cm_restart_application_main(argc, argv);
}

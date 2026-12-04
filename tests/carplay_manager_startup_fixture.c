/* Actual application entry point with firmware initialization replaced only in
 * this host fixture. Model native initialization resetting signal dispositions. */
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#define CM_LOG_PATH getenv("CM_STARTUP_TEST_LOG")
#define main cm_test_application_main
#include "../src/carplay_manager/carplay_manager.c"
#undef main
#include "carplay_manager_service_fixture.h"
static int fixture_services_start(struct cm_manager *m) {
    (void)m;
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    return !getenv("CM_STARTUP_TEST_FAIL");
}
static void fixture_services_stop(struct cm_manager *m) {
    (void)m;
    cp_log_puts("fixture=native_shutdown");
}
void cm_native_state(struct cm_manager *m, unsigned epoch, enum cm_service_state state) {
    (void)m;
    (void)epoch;
    (void)state;
}
int cm_usb_worker(const char *path) {
    (void)path;
    return 1;
}
int cm_usb_session_worker(const char *path, const char *identity, const char *auth) {
    (void)path;
    (void)identity;
    (void)auth;
    return 1;
}
int main(int argc, char **argv) {
    return cm_test_application_main(argc, argv);
}

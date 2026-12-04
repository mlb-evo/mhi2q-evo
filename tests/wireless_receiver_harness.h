/* Host-only native transport seam. Pairing, startup gates and all receiver
 * protocol handlers are real; firmware COMM calls use the DSI model. */
#include "../src/carplay_manager/dsicarplay/dsicarplay_provider.h"
#include <pthread.h>
static struct dsicarplay_provider *fixture_dsi_start(const char *, int,
                                                     const struct dsicarplay_extension *);
static int fixture_dsi_stop(struct dsicarplay_provider *);
#include "../src/carplay_manager/wlan/receiver.c"
#define dsicarplay_start_extended fixture_dsi_start
#define dsicarplay_close fixture_dsi_stop
#include "../tools/wireless/receiver_cli.h"
#undef dsicarplay_start_extended
#undef dsicarplay_close
#include "wireless_receiver_fixture.h"
static unsigned long fixture_generation;
#define FIXTURE_HMI_CONFIG_ENV "WCP_TEST_HMI_CONFIG_FILE"
/* Embedded mode: the fixture owns logger, signals and provider like the
 * manager; the receiver must return them untouched. */
static int fixture_embedded_run(int argc, char **argv) {
    if (cp_log_start(STDOUT_FILENO, "manager-fixture"))
        return 1;
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, cli_signal);
    signal(SIGINT, cli_signal);
    signal(SIGALRM, SIG_IGN);
    alarm(120);
    struct dsicarplay_provider *dsi = fixture_dsi_start(DSICARPLAY_STOCK_FRAMEWORK, 1, NULL);
    assert(dsi);
    int status = wlan_receiver_cli(argc, argv, dsi);
    /* Core teardown leaves all process/provider ownership with the manager. */
    struct sigaction action;
    assert(!sigaction(SIGTERM, NULL, &action) && action.sa_handler == cli_signal);
    assert(alarm(0) > 0);
    assert(dsicarplay_active(dsi));
    assert(dsicarplay_phone_begin(dsi));
    dsicarplay_phone_end(dsi);
    fixture_dsi_stop(dsi);
    cp_log_puts("embedded_receiver=returned provider_and_process_owner_preserved");
    cp_log_stop();
    return status;
}
/* The test HMI configuration arrives when the revision file advances; it is
 * also offered again to every new native attempt. */
static pthread_t fixture_config_thread;
static volatile int fixture_config_stop;
static void *fixture_config_poll(void *context) {
    struct dsicarplay_provider *d = context;
    uint64_t offered_attempt = 0;
    while (!fixture_config_stop) {
        const char *path = getenv(FIXTURE_HMI_CONFIG_ENV);
        unsigned long revision = 0;
        FILE *input = path ? fopen(path, "r") : NULL;
        if (input) {
            if (fscanf(input, "%lu", &revision) != 1) {
                revision = 0;
            }
            assert(!fclose(input));
        }
        uint64_t attempt = dsicarplay_attempt_generation(d);
        if (revision && (revision > fixture_generation || attempt != offered_attempt)) {
            struct dm_configuration value = receiver_fixture_configuration();
            if (dsicarplay_configuration_for(d, 0, dsicarplay_attempt_generation(d), &value) ==
                WD_OK) {
                fixture_generation = revision;
                offered_attempt = attempt;
            }
        }
        struct timespec pause = {0, 2000000};
        nanosleep(&pause, NULL);
    }
    return NULL;
}
static struct dsicarplay_provider *fixture_dsi_start(const char *framework, int active,
                                                     const struct dsicarplay_extension *extension) {
    if (extension || !framework || strcmp(framework, DSICARPLAY_STOCK_FRAMEWORK)) {
        return NULL;
    }
    struct dsicarplay_provider *d = dsicarplay_start_extended(NULL, active, NULL);
    if (d) {
        fixture_config_stop = 0;
        assert(!pthread_create(&fixture_config_thread, NULL, fixture_config_poll, d));
    }
    return d;
}
static int fixture_dsi_stop(struct dsicarplay_provider *d) {
    fixture_config_stop = 1;
    assert(!pthread_join(fixture_config_thread, NULL));
    return dsicarplay_close(d);
}
static int fixture_main(int argc, char **argv, int embedded) {
    return embedded ? fixture_embedded_run(argc, argv) : wlan_receiver_cli(argc, argv, NULL);
}

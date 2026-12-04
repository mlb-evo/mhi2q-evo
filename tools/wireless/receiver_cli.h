#ifndef WLAN_RESEARCH_RECEIVER_CLI_H
#define WLAN_RESEARCH_RECEIVER_CLI_H
#include "../../src/carplay_manager/dsicarplay/dsicarplay_provider.h"
/* Included after receiver.c by the research executable and CLI-based fixtures. */
#define MODE_PROBE_MAX_SECONDS 300u

static volatile sig_atomic_t probe_stop;
static void probe_signal(int sig) {
    (void)sig;
    probe_stop = 1;
}
static int wlan_hmi_probe(int argc, char **argv) {
    struct dsicarplay_provider *d;
    char *end;
    unsigned long duration;
    uint64_t deadline;
    int status = 0;
    if (argc != 3) {
        return 2;
    }
    errno = 0;
    duration = strtoul(argv[2], &end, 10);
    if (errno || !argv[2][0] || *end || !duration || duration > MODE_PROBE_MAX_SECONDS) {
        return 2;
    }
    if (cp_log_start(STDOUT_FILENO, "DSI")) {
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, probe_signal);
    signal(SIGTERM, probe_signal);
    d = dsicarplay_start_extended(DSICARPLAY_STOCK_FRAMEWORK, 0, NULL);
    if (!d) {
        cp_log_stop();
        return 1;
    }
    deadline = airplay_clock_now_ms() + duration * 1000u;
    while (!probe_stop && airplay_clock_now_ms() < deadline) {
        struct timespec pause = {0, 100000000};
        dsicarplay_drain(d);
        if (dsicarplay_failed(d)) {
            status = 1;
            break;
        }
        nanosleep(&pause, NULL);
    }
    dsicarplay_close(d);
    cp_log_stop();
#ifdef __QNXNTO__
    _exit(status);
#endif
    return status;
}

static int wlan_receiver_parse_cli(int argc, char **argv, struct wlan_receiver_config *config,
                                   const char **dsi_framework, int *dsi_active) {
    int next_arg = 10;
    const char *handoff_helper = NULL, *handoff_config = NULL, *wifi_config = NULL;
    const char *bluetooth_id = NULL;
    unsigned seconds, main_video = 0, cluster_video = 0;
    *dsi_framework = NULL;
    *dsi_active = 0;
    if (argc > next_arg && !strncmp(argv[next_arg], "--video=", 8)) {
        const char *mode = argv[next_arg++] + 8;
        if (!strcmp(mode, "both")) {
            main_video = cluster_video = 1;
        } else if (!strcmp(mode, "main")) {
            main_video = 1;
        } else if (!strcmp(mode, "cluster")) {
            cluster_video = 1;
        } else if (strcmp(mode, "none")) {
            return 2;
        }
    }
    if (argc > next_arg && !strncmp(argv[next_arg], WI_BLUETOOTH_ARGUMENT_PREFIX,
                                    sizeof(WI_BLUETOOTH_ARGUMENT_PREFIX) - 1u)) {
        bluetooth_id = argv[next_arg++] + sizeof(WI_BLUETOOTH_ARGUMENT_PREFIX) - 1u;
    }
    if (argc > next_arg && !strcmp(argv[next_arg], "--bluetooth-handoff")) {
        if (argc < next_arg + 3) {
            return 2;
        }
        handoff_helper = argv[next_arg + 1];
        handoff_config = argv[next_arg + 2];
        next_arg += 3;
    }
    if (argc > next_arg && !strcmp(argv[next_arg], "--dsicarplay")) {
        if (argc < next_arg + 2) {
            return 2;
        }
        *dsi_framework = DSICARPLAY_STOCK_FRAMEWORK;
        if (!strcmp(argv[next_arg + 1], "active")) {
            *dsi_active = 1;
        } else if (strcmp(argv[next_arg + 1], "observe")) {
            return 2;
        }
        next_arg += 2;
    }
    if (argc > next_arg && !strcmp(argv[next_arg], "--wireless-config")) {
        if (argc < next_arg + 2 || argv[next_arg + 1][0] != '/') {
            return 2;
        }
        wifi_config = argv[next_arg + 1];
        next_arg += 2;
    }
    if (argc != next_arg + 2) {
        cp_log_puts("usage: receiver IDENTITY PEER DEVICE_ID BIND TOKEN GATE SECONDS diagnostic "
                    "SAP_HELPER [--video=main|cluster|both|none] [--bluetooth-id=MAC] "
                    "[--bluetooth-handoff HELPER CONFIG] [--dsicarplay observe|active] "
                    "[--wireless-config FILE] IAP_IDENTITY IAP_HELPER\n");
        return 2;
    }
    if (argc > next_arg && !strncmp(argv[next_arg], "--", 2)) {
        return 2;
    }
    /* argv[8] is an explicit mode word, preventing accidental generic server use. */
    if (strcmp(argv[8], "diagnostic") || strlen(argv[5]) != WCC_TOKEN_BYTES) {
        return 2;
    }
    {
        unsigned i;
        for (i = 0; i < WCC_TOKEN_BYTES; i++) {
            if (!((argv[5][i] >= '0' && argv[5][i] <= '9') ||
                  (argv[5][i] >= 'a' && argv[5][i] <= 'f'))) {
                return 2;
            }
        }
    }
    {
        char *end;
        errno = 0;
        unsigned long duration = strtoul(argv[7], &end, 10);
        if (errno || !argv[7][0] || *end || duration > WR_MAX_PROBE_SECONDS ||
            (duration != WR_SERVICE_SECONDS && duration < WR_MIN_PROBE_SECONDS)) {
            return 2;
        }
        seconds = (unsigned)duration;
    }
    if (!inet_pton(AF_INET, argv[4], &config->bind_address)) {
        cp_log_puts("stop=config_or_store stage=bind_address reason=invalid_ipv4");
        return 1;
    }
    config->identity_path = argv[1];
    config->peer_path = argv[2];
    config->device_id = argv[3];
    config->bluetooth_id = bluetooth_id;
    config->token = argv[5];
    config->gate_path = argv[6];
    config->duration_seconds = seconds;
    config->sap_helper = argv[9];
    config->audio_helper = getenv("CARPLAY_AUDIO_HELPER");
    config->main_video = main_video;
    config->cluster_video = cluster_video;
    config->handoff_helper = handoff_helper;
    config->handoff_config = handoff_config;
    config->wifi_config = wifi_config;
    config->iap_identity_path = argv[next_arg];
    config->iap_helper = argv[next_arg + 1];
    return 0;
}

/* Research/test managed host: the receiver runs only under a host with a
 * session, as in carplay_manager. One process serves one session attempt. */
static volatile sig_atomic_t cli_stop;
static void cli_signal(int sig) {
    (void)sig;
    cli_stop = 1;
}
static int cli_stopping(void *context) {
    (void)context;
    return cli_stop;
}
static int cli_event(void *context, enum wlan_receiver_event event) {
    (void)context;
    cp_log_printf("receiver_host event=%s\n", event == WR_SESSION_LISTENING ? "listening"
                                              : event == WR_SESSION_STARTED ? "started"
                                                                            : "ended");
    return 1;
}
/* Tests read the bound port from this line, as the manager receives it. */
static int cli_listening(void *context, unsigned port, const unsigned char *public_key,
                         size_t key_size) {
    (void)context;
    (void)public_key;
    (void)key_size;
    cp_log_printf("receiver_host listening port=%u\n", port);
    return 1;
}
/* Local test-host session generation; the manager uses its launch generation. */
#define CLI_SESSION_GENERATION 1u
static int wlan_receiver_cli_host(const struct wlan_receiver_config *config,
                                  struct dsicarplay_provider *provider, int (*stopping)(void *)) {
    const struct wlan_receiver_session session = {CLI_SESSION_GENERATION, cli_event, NULL,
                                                  cli_listening};
    const struct wlan_receiver_host host = {stopping, NULL, provider, getppid(), &session};
    return wlan_receiver_run(config, &host);
}
static int wlan_receiver_cli(int argc, char **argv, struct dsicarplay_provider *provider) {
    if (!provider && argc > 1 && !strcmp(argv[1], "--dsicarplay-probe")) {
        return wlan_hmi_probe(argc, argv);
    }
    struct wlan_receiver_config config = {0};
    const char *dsi_framework;
    int dsi_active;
    int status = wlan_receiver_parse_cli(argc, argv, &config, &dsi_framework, &dsi_active);
    if (status) {
        return status;
    }
    if (provider) {
        /* Embedded fixture: the caller owns logger, signals and provider. */
        if (dsi_framework && dsicarplay_active(provider) != dsi_active) {
            return 1;
        }
        return wlan_receiver_cli_host(&config, provider, cli_stopping);
    }
    if (cp_log_start(STDOUT_FILENO, "WR")) {
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, cli_signal);
    signal(SIGINT, cli_signal);
    signal(SIGALRM, cli_signal);
    alarm(config.duration_seconds ? config.duration_seconds + WR_ALARM_GRACE_SECONDS : 0);
    struct dsicarplay_provider *owned =
        dsi_framework ? dsicarplay_start_extended(dsi_framework, dsi_active, NULL) : NULL;
    status = owned ? wlan_receiver_cli_host(&config, owned, cli_stopping) : 1;
    if (!owned) {
        cp_log_puts("stop=platform reason=dsicarplay_required");
    }
    if (owned) {
        dsicarplay_close(owned);
    }
    alarm(0);
    cp_log_stop();
#ifdef __QNXNTO__
    /* COMM static destructors are unsafe after its explicit teardown. */
    if (dsi_framework) {
        _exit(status);
    }
#endif
    return status;
}
#endif

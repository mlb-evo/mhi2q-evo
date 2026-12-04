/* Actual entry/runtime/channel, boundary mocks only for firmware services and
 * receiver protocol loop (the latter has its own real simulated-phone suite). */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#define main cm_application_main
#include "../src/carplay_manager/carplay_manager.c"
#undef main
#include "../src/carplay_manager/shared_services.h"
#include "../src/carplay_manager/usb/runtime.h"
#include "../src/carplay_manager/wlan_bootstrap.h"
#include "../src/common/carplay_session_channel.h"
#include "../src/common/local_process.h"
#include "../src/carplay_manager/wlan/receiver.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_provider.h"
#include <assert.h>
#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>

static struct cm_manager *current_manager;
static unsigned starts, closes, usb_runs, core_runs, states, parameters_before_services;
static unsigned wired_creates, wired_closes;
enum {
    SCENARIO_SERVICE_START_FAILURE = 9,
    SCENARIO_BAD_OFFER = 10,
    SCENARIO_BOOTSTRAP_LOSS_AFTER_NETWORK = 11,
    SCENARIO_WIRED_START_FAILURE = 12,
    SCENARIO_USB_SI_LOSS = 13,
    SCENARIO_COUNT = 14
};
static unsigned usb_scenario(unsigned mode) {
    return mode < 2 || mode == SCENARIO_WIRED_START_FAILURE || mode == SCENARIO_USB_SI_LOSS;
}
static int rejected_before_services(unsigned mode) {
    return mode == 2 || (!usb_scenario(mode) && mode >= 4 && mode != 7 &&
                         mode != SCENARIO_SERVICE_START_FAILURE &&
                         mode != SCENARIO_BOOTSTRAP_LOSS_AFTER_NETWORK);
}
static int release_fd;
static unsigned scenario_mode, fixture_dead;
static void check_bootstrap_paths(const struct cp_session_bootstrap *bootstrap) {
    const uint64_t generations[] = {1, 2, 14, UINT64_MAX};
    struct cm_wlan_config arguments;
    assert(!cm_wlan_config_init(&arguments, bootstrap, 0));
    for (unsigned i = 0; i < sizeof(generations) / sizeof(generations[0]); ++i) {
        assert(cm_wlan_config_init(&arguments, bootstrap, generations[i]));
        const struct wlan_receiver_config *config = &arguments.receiver;
        const char *paths[] = {config->gate_path,      config->sap_helper,
                               config->audio_helper,   config->iap_identity_path,
                               config->iap_helper,     config->wifi_config,
                               config->handoff_helper, config->handoff_config};
        const char *prefixes[] = {"wcp-auth",         "wcp-sap",         "wcp-audio",
                                  "wcp-iap-identity", "wcp-iap-mfi",     "wcp-iap-wifi",
                                  "wcp-bt-handoff",   "wcp-bt-framework"};
        for (unsigned j = 0; j < sizeof(paths) / sizeof(paths[0]); ++j) {
            char expected[96];
            int n = snprintf(expected, sizeof(expected), "/tmp/%s-%ld-%llu%s", prefixes[j],
                             (long)bootstrap->owner_pid, (unsigned long long)generations[i],
                             j + 1 == sizeof(paths) / sizeof(paths[0]) ? ".json" : "");
            assert(n > 0 && (size_t)n < sizeof(expected) && !strcmp(paths[j], expected));
        }
    }
    /* One profile: main+cluster video, BT handoff, unbounded lifetime. */
    assert(cm_wlan_config_init(&arguments, bootstrap, 14));
    assert(arguments.receiver.main_video && arguments.receiver.cluster_video &&
           !arguments.receiver.duration_seconds && arguments.receiver.handoff_helper &&
           arguments.receiver.handoff_config);
}
/* Actual host process identity; boundary shim simulates loss or wrong UID. */
int cm_fixture_process_identity(pid_t pid, struct cp_process_identity *out) {
    if (fixture_dead) {
        errno = ESRCH;
        return 0;
    }
    if (!cp_process_identity_read(pid, out)) {
        return 0;
    }
    if (scenario_mode == 6) {
        ++out->peer.uid;
    }
    return 1;
}
static enum cm_service_state reported[4];
static void wait_release(void) {
    char value;
    struct pollfd p = {release_fd, POLLIN, 0};
    assert(poll(&p, 1, 5000) == 1 && read(release_fd, &value, 1) == 1);
}
int cm_shared_services_start(struct cm_manager *m, int active, struct cm_shared_services **out) {
    assert(active && !*out && !starts);
    current_manager = m;
    starts++;
    *out = (struct cm_shared_services *)m;
    m->native = m;
    if (scenario_mode) {
        /* Parent releases this only after receiving the real channel ACK.
         * The previous publication-before-ACK order would time out here. */
        wait_release();
        parameters_before_services = 1;
    }
    if (scenario_mode == SCENARIO_SERVICE_START_FAILURE) {
        return 0;
    }
    /* Model COMM init/setup arriving during service publication, before this
     * startup function returns. The real runtime must retain queued setup. */
    m->started = m->initialized = m->setup = 1;
    m->epoch = 9;
    return 1;
}
struct dsicarplay_provider *cm_shared_services_provider(const struct cm_shared_services *s) {
    return (struct dsicarplay_provider *)s;
}
int cm_shared_services_stop(struct cm_shared_services **s) {
    if (*s) {
        assert(starts == 1 && !closes && current_manager->owner_alive == NULL);
        assert(wired_closes == (wired_creates && scenario_mode != SCENARIO_WIRED_START_FAILURE));
        ++closes;
        current_manager->native = NULL;
        *s = NULL;
    }
    return 1;
}
struct cm_usb_runtime *cm_usb_runtime_create(struct cm_manager *m,
                                             struct dsicarplay_provider *provider) {
    assert(usb_scenario(scenario_mode) && m == current_manager && m->native == m);
    assert(provider == (struct dsicarplay_provider *)m && starts == 1 && !closes);
    assert(!wired_creates && !wired_closes && !usb_runs);
    ++wired_creates;
    return scenario_mode == SCENARIO_WIRED_START_FAILURE ? NULL : (struct cm_usb_runtime *)m;
}
void cm_usb_runtime_close(struct cm_usb_runtime **slot) {
    if (*slot) {
        assert((struct cm_manager *)*slot == current_manager && current_manager->native);
        assert(wired_creates == 1 && !wired_closes && usb_runs == 1 && !closes);
        ++wired_closes;
        *slot = NULL;
    }
}
int dsicarplay_failed(struct dsicarplay_provider *d) {
    assert(d);
    return 0;
}
void cm_native_state(struct cm_manager *m, unsigned epoch, enum cm_service_state state) {
    assert(m == current_manager && epoch == m->epoch && states < 4 && !closes);
    reported[states++] = state;
}
int cm_usb_worker(const char *s) {
    (void)s;
    return 1;
}
int cm_usb_session_worker(const char *a, const char *b, const char *c) {
    (void)a;
    (void)b;
    (void)c;
    return 1;
}
static int usb_run(struct cm_manager *m, const volatile sig_atomic_t *signal) {
    assert(!*signal);
    assert(!core_runs && !m->wireless_core_bound && wired_creates == 1 && !wired_closes);
    assert(m->owner_alive(m->owner_context) == (scenario_mode != SCENARIO_USB_SI_LOSS));
    ++usb_runs;
    wait_release();
    return 0;
}
int wlan_receiver_run(const struct wlan_receiver_config *config,
                      const struct wlan_receiver_host *host) {
    struct in_addr ip;
    assert(config && inet_pton(AF_INET, "192.0.2.1", &ip) == 1);
    assert(config->bind_address.s_addr == ip.s_addr);
    assert(!strcmp(config->device_id, "02:AB:CD:04:05:06"));
    assert(!strcmp(config->bluetooth_id, "02:07:08:09:0A:0B"));
    assert(!strcmp(config->token, "0123456789abcdef0123456789abcdef"));
    assert(!strcmp(config->identity_path, "/mnt/persist/wcp-receiver.identity"));
    assert(!strcmp(config->peer_path, "/mnt/persist/wcp-receiver.peer"));
    assert(!config->duration_seconds && config->main_video && config->cluster_video);
    char audio[96], framework[96];
    snprintf(audio, sizeof(audio), "/tmp/wcp-audio-%ld-14", (long)getppid());
    snprintf(framework, sizeof(framework), "/tmp/wcp-bt-framework-%ld-14.json", (long)getppid());
    assert(!strcmp(config->audio_helper, audio));
    assert(!strcmp(config->handoff_config, framework));
    assert(!strcmp(getenv("CARPLAY_AUDIO_HELPER"), "fixture-sentinel"));
    assert(host && host->provider == (void *)current_manager &&
           host->authorization_owner == getppid());
    assert(host->session && host->session->generation == 14 && !host->stopping(host->context));
    assert(!usb_runs && !wired_creates && current_manager->wireless_core_bound);
    ++core_runs;
    wait_release();
    const unsigned char key[CP_BT_PUBLIC_KEY_BYTES] = {1};
    assert(!host->session->event(host->session->context, WR_SESSION_LISTENING));
    assert(host->session->listening &&
           host->session->listening(host->session->context, 7000, key, sizeof(key)));
    assert(host->session->event(host->session->context, WR_SESSION_LISTENING));
    assert(current_manager->session_ready);
    if (scenario_mode == 7) {
        fixture_dead = 1;
        struct timespec delay = {0, 300000000};
        nanosleep(&delay, NULL);
        assert(host->stopping(host->context));
        fixture_dead = 0;
        assert(host->stopping(host->context)); /* Loss cannot recover this launch. */
        assert(!host->session->event(host->session->context, WR_SESSION_STARTED));
    } else {
        assert(host->session->event(host->session->context, WR_SESSION_STARTED));
        if (scenario_mode == SCENARIO_BOOTSTRAP_LOSS_AFTER_NETWORK) {
            fixture_dead = 1;
            struct timespec delay = {0, 300000000};
            nanosleep(&delay, NULL);
            assert(!host->stopping(host->context)); /* Wi-Fi no longer borrows BT liveness. */
            fixture_dead = 0;
            /* Phone whole TEARDOWN: a completed teardown, as on USB. */
            assert(host->session->event(host->session->context, WR_SESSION_ENDED));
            assert(!host->session->event(host->session->context, WR_SESSION_ENDED));
            return 0;
        }
    }
    current_manager->cancel = 1;
    ++current_manager->epoch;
    assert(host->stopping(host->context));
    return 0;
}
static int signals_ready(void) {
    return 1;
}
static void scenario(unsigned mode) {
    char directory[] = "/tmp/unified-manager.XXXXXX";
    struct sockaddr_un address;
    int gate[2], log_pipe[2];
    assert(mkdtemp(directory) && !pipe(gate) && !pipe(log_pipe));
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    assert(snprintf(address.sun_path, sizeof(address.sun_path), "%s/socket", directory) > 0);
    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listener >= 0 && !bind(listener, (struct sockaddr *)&address, sizeof(address)) &&
           !listen(listener, 1));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        scenario_mode = mode;
        close(listener);
        close(gate[1]);
        close(log_pipe[0]);
        release_fd = gate[0];
        struct cm_manager m = {0};
        assert(!pthread_mutex_init(&m.mutex, NULL) && !pthread_cond_init(&m.condition, NULL));
        assert(!cp_log_start(log_pipe[1], "unified-test"));
        char owner[32];
        snprintf(owner, sizeof(owner), "%ld", (long)getppid());
        char *argv[] = {"/manager",         "--si-session", address.sun_path,
                        "--wireless-owner", owner,          "--",
                        "receiver",         "fixture",      NULL};
        int argc = mode == 0 ? 1 : mode == 5 ? 8 : 3;
        assert(!setenv("CARPLAY_AUDIO_HELPER", "fixture-sentinel", 1));
        volatile sig_atomic_t interrupted_test = 0;
        int result = cm_unified_run(&m, argc, argv, usb_run, &interrupted_test, signals_ready);
        if (rejected_before_services(mode)) {
            assert(result && !starts && !closes && !core_runs && !usb_runs);
            cp_log_stop();
            close(gate[0]);
            _exit(0);
        }
        assert(result == (mode == 7 || mode == SCENARIO_SERVICE_START_FAILURE ||
                          mode == SCENARIO_WIRED_START_FAILURE || mode == SCENARIO_USB_SI_LOSS));
        assert(parameters_before_services == !!mode);
        assert(starts == 1 && closes == 1 && !m.native && !m.owner_alive && !m.owner_context);
        assert(wired_creates == usb_scenario(mode));
        assert(usb_runs == (usb_scenario(mode) && mode != SCENARIO_WIRED_START_FAILURE));
        assert(core_runs == (!usb_scenario(mode) && mode != SCENARIO_SERVICE_START_FAILURE));
        if (core_runs) {
            if (mode == 7) {
                assert(states == 3 && reported[0] == CM_SETUP_COMPLETED &&
                       reported[1] == CM_STOPPED && reported[2] == CM_TEARDOWN_COMPLETE);
            } else {
                assert(states == 4 && reported[0] == CM_SETUP_COMPLETED &&
                       reported[1] == CM_STARTED && reported[2] == CM_STOPPED &&
                       reported[3] == CM_TEARDOWN_COMPLETE);
            }
        } else {
            assert(!states);
        }
        pthread_cond_destroy(&m.condition);
        pthread_mutex_destroy(&m.mutex);
        cp_log_stop();
        close(gate[0]);
        _exit(0);
    }
    close(gate[0]);
    close(log_pipe[1]);
    int fd = -1;
    if (mode) {
        fd = accept(listener, NULL, NULL);
        assert(fd >= 0);
        struct cp_session_descriptor d = {usb_scenario(mode) ? CP_SESSION_USB : CP_SESSION_WLAN,
                                          (uint32_t)child,
                                          9,
                                          CP_SESSION_CONNECTOR_NEW,
                                          usb_scenario(mode) ? 1 : CP_SESSION_NO_USB_SLOT,
                                          11,
                                          12,
                                          13,
                                          14};
        struct cp_session_channel c;
        if (mode >= 3 && !usb_scenario(mode)) {
            struct cp_process_identity owner;
            assert(cp_process_identity_read(getpid(), &owner));
            struct cp_session_bootstrap b = {0};
            b.owner_pid = getpid();
            b.owner_uid = geteuid();
            /* Mode 8 (formerly a non-SI offer) now checks a foreign owner GID. */
            b.owner_gid = getegid() + (mode == 8);
            b.owner_birth = owner.birth + (mode == 4);
            memcpy(b.bootstrap.token, "0123456789abcdef0123456789abcdef", 32);
            const unsigned char ip[] = {192, 0, 2, 1}, device[] = {2, 0xab, 0xcd, 4, 5, 6},
                                address[] = {2, 7, 8, 9, 10, 11};
            memcpy(b.bootstrap.ip, ip, sizeof(ip));
            memcpy(b.bootstrap.device, device, sizeof(device));
            memcpy(b.bootstrap.address, address, sizeof(address));
            b.bootstrap.serial[0] = 'S';
            b.bootstrap.serial_size = 1;
            if (mode == 3) {
                check_bootstrap_paths(&b);
            }
            assert(cp_session_channel_server_bootstrap(&c, fd, &d, geteuid(), &b));
        } else {
            assert(cp_session_channel_server(&c, fd, &d, geteuid()));
        }
        if (mode == SCENARIO_BAD_OFFER) {
            c.wire[0] ^= 1; /* Independent malformed-magic input. */
        }
        for (unsigned i = 0; i < 5000 && c.state != CP_SESSION_CHANNEL_ACTIVE; ++i) {
            enum cp_session_channel_state state = cp_session_channel_pump(&c);
            if (state == CP_SESSION_CHANNEL_FAILED && rejected_before_services(mode)) {
                break;
            }
            assert(state != CP_SESSION_CHANNEL_FAILED);
            struct pollfd p = {fd, POLLIN, 0};
            if (cp_session_channel_wants_write(&c)) {
                p.events |= POLLOUT;
            }
            assert(poll(&p, 1, 1) >= 0);
        }
        assert(c.state == (rejected_before_services(mode) ? CP_SESSION_CHANNEL_FAILED
                                                          : CP_SESSION_CHANNEL_ACTIVE));
    }
    if (mode == SCENARIO_USB_SI_LOSS) {
        assert(!shutdown(fd, SHUT_WR));
    }
    if (!rejected_before_services(mode)) {
        size_t releases = mode ? 2 : 1;
        assert(write(gate[1], "xx", releases) == (ssize_t)releases);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    char diagnostics[8192];
    size_t used = 0;
    for (;;) {
        assert(used < sizeof(diagnostics) - 1);
        ssize_t size = read(log_pipe[0], diagnostics + used, sizeof(diagnostics) - 1 - used);
        if (size < 0 && errno == EINTR) {
            continue;
        }
        assert(size >= 0);
        if (!size) {
            break;
        }
        used += (size_t)size;
    }
    diagnostics[used] = 0;
    const char *expected_stage = NULL;
    if (mode == 2) {
        expected_stage = "stage=bootstrap_offer reason=missing";
    } else if (mode == 4 || mode == 6 || mode == 8) {
        expected_stage = "stage=bootstrap_owner reason=validation";
    } else if (mode == 5) {
        expected_stage = "stage=session_arguments reason=validation errno=0";
    } else if (mode == SCENARIO_SERVICE_START_FAILURE) {
        expected_stage = "stage=shared_services reason=initialization errno=0";
    } else if (mode == SCENARIO_WIRED_START_FAILURE) {
        expected_stage = "stage=wired_runtime reason=initialization errno=0";
    } else if (mode == SCENARIO_BAD_OFFER) {
        expected_stage = "stage=si_offer reason=channel";
    }
    const char *failure = strstr(diagnostics, "carplay_manager=startup_failed");
    assert((failure != NULL) == (expected_stage != NULL));
    if (failure) {
        assert(strstr(failure, expected_stage));
        assert(!strstr(failure + 1, "carplay_manager=startup_failed"));
    }
    assert(strstr(diagnostics, "carplay_manager=cleanup_services complete=1 retained=0"));
    assert(strstr(diagnostics, "carplay_manager=cleanup_end status="));
    assert(strstr(diagnostics, "channel_close_errno=0"));
    if (mode == SCENARIO_USB_SI_LOSS) {
        assert(strstr(diagnostics, "carplay_manager=owner_lost reason=si_channel"));
    }
    assert(!strstr(diagnostics, "0123456789abcdef0123456789abcdef"));
    close(log_pipe[0]);
    if (fd >= 0) {
        close(fd);
    }
    close(listener);
    close(gate[1]);
    assert(!unlink(address.sun_path) && !rmdir(directory));
}
int main(void) {
    for (unsigned i = 0; i < SCENARIO_COUNT; ++i) {
        scenario(i);
    }
    return 0;
}

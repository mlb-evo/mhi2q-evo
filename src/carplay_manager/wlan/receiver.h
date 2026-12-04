#ifndef WLAN_RECEIVER_H
#define WLAN_RECEIVER_H
#include <sys/types.h>
#include <stdint.h>
#include <stddef.h>
#include <netinet/in.h>

struct dsicarplay_provider;
struct wlan_receiver_config {
    struct in_addr bind_address;
    const char *identity_path, *peer_path, *device_id, *bluetooth_id;
    const char *token, *gate_path;
    const char *sap_helper, *audio_helper, *wifi_config, *iap_identity_path, *iap_helper;
    const char *handoff_helper, *handoff_config;
    unsigned duration_seconds, main_video, cluster_video;
};
/* The orchestrator owns process logger/signals and the shared platform port.
 * stopping runs on the receiver thread; the caller supplies synchronization.
 * All configuration and host pointers remain valid through return. Only one session may use
 * a platform at a time; the owner joins cleanup before starting a replacement.
 * authorization_owner is the actual bootstrap owner, never inferred getppid.
 * In managed mode it authorizes startup only; accepted protected STARTED
 * transfers lifetime to the current SI/manager-owned Wi-Fi control session.
 * The receiver runs only under a managed host with a session (2026-11-09: the
 * standalone and external SI lease modes are removed). */
/* WR_SESSION_ENDED: the phone's whole TEARDOWN closed the session (reply
 * drained or drain deadline), as USB reports a teardown-complete end. */
enum wlan_receiver_event { WR_SESSION_LISTENING, WR_SESSION_STARTED, WR_SESSION_ENDED };
struct wlan_receiver_session {
    uint64_t generation;
    int (*event)(void *context, enum wlan_receiver_event);
    void *context;
    /* Actual bound listener and identity public key, before LISTENING event.
     * Borrowed bytes valid only for this synchronous callback. */
    int (*listening)(void *context, unsigned port, const unsigned char *public_key,
                     size_t key_size);
};
struct wlan_receiver_host {
    int (*stopping)(void *);
    void *context;
    /* The shared native (DSI) provider; required for a managed run. */
    struct dsicarplay_provider *provider;
    pid_t authorization_owner;
    /* Required: events go directly to the manager. */
    const struct wlan_receiver_session *session;
};
/* Runs the actual pairing/control/event/type130/media loop in this process.
 * No signal/alarm/logger changes, platform start/stop, exit or _exit.
 * The owner must initialize cp_log and ignore SIGPIPE before starting workers. */
int wlan_receiver_run(const struct wlan_receiver_config *, const struct wlan_receiver_host *);
#endif

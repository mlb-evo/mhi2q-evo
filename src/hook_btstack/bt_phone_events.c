/* P5092 connection-event adapter. No boot-time discovery/polling thread. */
#define _POSIX_C_SOURCE 200809L
#include "bt_phone_abi.h"
#include "bt_phone_lifecycle.h"
#include "btstack_fingerprint.h"
#include "../common/async_log.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int bt_auth_prepare(void);
int bt_wireless_prepare(const char *);
const char *bt_wireless_error(void);
int bt_rfcomm_begin_generation(uint64_t);
int bt_rfcomm_retryable_open(void);
void bt_rfcomm_report(FILE *);
void bt_rfcomm_finish_generation(void);
void bt_rfcomm_cancel_generation(void);
int bt_sdp_begin_generation(uint64_t);
int bt_sdp_submit_remote(int, uint32_t);
void bt_sdp_report(FILE *);
void bt_sdp_retire(void);
const char *bt_sdp_wait_reason(void);

/* Internal backoff policy; actual remote state is revalidated by fresh SDP. */
enum { BT_PHONE_OPEN_RETRY_MS = 1000 };

static struct bt_phone_lifecycle phones;
static char session_token[33];
static unsigned enabled;
static struct bt_phone_task *running_task;

static uint64_t now_ms(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) {
        return 0;
    }
    return (uint64_t)now.tv_sec * 1000 + (unsigned)now.tv_nsec / 1000000;
}
int bt_cm_session_current(void) {
    return bt_phone_current(__sync_val_compare_and_swap(&running_task, NULL, NULL));
}
/* BlueSDK's own enumerator returns these four permanent slots. A task retains
 * only address/generation, never the callback's borrowed remote pointer. */
static uint32_t find_remote(int fd, const unsigned char *address) {
    for (unsigned i = 0; i < BT_PHONE_PEERS; ++i) {
        unsigned char bytes[BT_PHONE_REMOTE_STATE_OFFSET + 1];
        uint32_t remote = BT_PHONE_REMOTE_TABLE + i * BT_PHONE_REMOTE_BYTES;
        if (pread(fd, bytes, sizeof(bytes), remote) != (ssize_t)sizeof(bytes)) {
            return 0;
        }
        if (bytes[BT_PHONE_REMOTE_KIND_OFFSET] == BT_PHONE_REMOTE_KIND &&
            bytes[BT_PHONE_REMOTE_STATE_OFFSET] == BT_PHONE_REMOTE_CONNECTED &&
            !memcmp(bytes + BT_PHONE_REMOTE_ADDRESS_OFFSET, address, BT_PHONE_ADDRESS_BYTES)) {
            return remote;
        }
    }
    return 0;
}
static void *run_connection(void *argument) {
    struct bt_phone_task *task = argument;
    const struct timespec delay = {0, BT_PHONE_READY_RETRY_NS};
    char path[64];
    int fd = -1, submitted = 0, begun = 0, retry_open = 0;
    pthread_mutex_t *sdk = NULL;
    (void)__sync_lock_test_and_set(
        &running_task, task); /* One bootstrap worker at a time; lifecycle retains tasks. */
    cp_log_printf("bt_phone stage=worker_begin generation=%llu mono_ms=%llu\n",
                  (unsigned long long)task->generation, (unsigned long long)now_ms());
    snprintf(path, sizeof(path), "/proc/%ld/as", (long)getpid());
    fd = open(path, O_RDONLY);
    if (fd < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        cp_log_printf("bt_phone stage=memory_open_failed errno=%d\n", errno);
        goto done;
    }
    uint32_t pointer = 0;
    if (pread(fd, &pointer, sizeof(pointer), BT_PHONE_SDK_MUTEX) != sizeof(pointer) || !pointer ||
        pointer % sizeof(uint32_t)) {
        cp_log_puts("bt_phone stage=invalid_sdk_mutex");
        goto done;
    }
    sdk = (pthread_mutex_t *)(uintptr_t)pointer;
    uint64_t deadline = now_ms() + BT_PHONE_READY_TIMEOUT_MS;
    int lock_result;
    while ((lock_result = pthread_mutex_trylock(sdk)) == EBUSY && bt_cm_session_current() &&
           now_ms() < deadline) {
        nanosleep(&delay, NULL);
    }
    if (lock_result) {
        goto done;
    }
    begun = bt_cm_session_current() && bt_rfcomm_begin_generation(task->generation);
    int query_ready = begun && bt_sdp_begin_generation(task->generation);
    pthread_mutex_unlock(sdk);
    cp_log_printf("bt_phone stage=prepare_begin generation=%llu mono_ms=%llu\n",
                  (unsigned long long)task->generation, (unsigned long long)now_ms());
    if (!query_ready || !bt_auth_prepare() || !bt_wireless_prepare(session_token)) {
        cp_log_printf("bt_phone stage=prepare_failed generation=%llu reason=%s\n",
                      (unsigned long long)task->generation, bt_wireless_error());
        goto done;
    }
    cp_log_printf("bt_phone stage=prepare_ready generation=%llu mono_ms=%llu\n",
                  (unsigned long long)task->generation, (unsigned long long)now_ms());
    deadline = now_ms() + BT_PHONE_READY_TIMEOUT_MS;
    const char *last_reason = NULL;
    while (bt_cm_session_current() && now_ms() < deadline) {
        int result = pthread_mutex_trylock(sdk);
        if (result == EBUSY) {
            nanosleep(&delay, NULL);
            continue;
        }
        if (result) {
            cp_log_printf("bt_phone stage=sdk_lock_failed error=%d\n", result);
            break;
        }
        uint32_t remote = bt_cm_session_current() ? find_remote(fd, task->address) : 0;
        int attempt = remote ? bt_sdp_submit_remote(fd, remote) : 0;
        const char *reason = remote ? bt_sdp_wait_reason() : "remote_missing";
        pthread_mutex_unlock(sdk);
        if (!last_reason || strcmp(reason, last_reason)) {
            cp_log_printf("bt_phone stage=discovery generation=%llu reason=%s mono_ms=%llu\n",
                          (unsigned long long)task->generation, reason,
                          (unsigned long long)now_ms());
            last_reason = reason;
        }
        if (attempt) {
            submitted = attempt > 0;
            break;
        }
        nanosleep(&delay, NULL);
    }
    if (submitted) {
        bt_sdp_report(NULL);
        bt_rfcomm_report(NULL);
    } else {
        cp_log_printf("bt_phone stage=bootstrap_not_submitted generation=%llu cancelled=%u\n",
                      (unsigned long long)task->generation, !bt_cm_session_current());
    }
done:
    if (sdk && begun) {
        pthread_mutex_lock(sdk);
        retry_open = submitted && bt_cm_session_current() && bt_rfcomm_retryable_open();
        bt_sdp_retire();
        bt_rfcomm_cancel_generation();
        pthread_mutex_unlock(sdk);
    }
    if (begun) {
        bt_rfcomm_finish_generation();
    }
    if (fd >= 0) {
        close(fd);
    }
    if (retry_open) {
        uint64_t retry_at = now_ms() + BT_PHONE_OPEN_RETRY_MS;
        while (bt_cm_session_current() && now_ms() < retry_at) {
            nanosleep(&delay, NULL);
        }
        cp_log_printf("bt_phone stage=open_retry generation=%llu queued=%u\n",
                      (unsigned long long)task->generation, bt_phone_retry_open(&phones, task));
    }
    (void)__sync_lock_test_and_set(&running_task, NULL);
    bt_phone_finished(&phones, task);
    return NULL;
}
static int spawn_connection(void *context, struct bt_phone_task *task) {
    pthread_attr_t attributes;
    pthread_t thread;
    (void)context;
    int error = pthread_attr_init(&attributes);
    if (error) {
        return error;
    }
    error = pthread_attr_setstacksize(&attributes, BT_PHONE_THREAD_STACK_BYTES);
    if (!error) {
        error = pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    }
    if (!error) {
        error = pthread_create(&thread, &attributes, run_connection, task);
    }
    pthread_attr_destroy(&attributes);
    return error;
}
int bt_phone_events_init(const char *token) {
    if (!token || strlen(token) != sizeof(session_token) - 1 || enabled) {
        return EINVAL;
    }
    /* The whole source ELF is pinned by packaging; additionally gate every
     * native body used by this library before enabling the callback adapter. */
    for (unsigned i = 0; i < sizeof(checks) / sizeof(checks[0]); ++i) {
        if (memcmp((const void *)(uintptr_t)checks[i].va, checks[i].bytes,
                   sizeof(checks[i].bytes))) {
            return ENOSYS;
        }
    }
    if (!bt_phone_lifecycle_init(&phones, spawn_connection, NULL)) {
        return EIO;
    }
    memcpy(session_token, token, sizeof(session_token));
    enabled = 1;
    cp_log_puts("bt_phone lifecycle=connect-event-thread-v1 discovery=remote_slots");
    return 0;
}
static void observe_event(const unsigned char *event) {
    const unsigned kind = event[0], status = event[1];
    if (kind == BT_PHONE_EVENT_FATAL || kind == BT_PHONE_EVENT_DEINITIALIZED) {
        bt_phone_stopping(&phones);
        return;
    }
    if (kind == BT_PHONE_EVENT_INITIALIZED) {
        if (status != BT_PHONE_STATUS_SUCCESS) {
            return;
        }
        bt_phone_resumed(&phones);
        /* One SDK-owned reconciliation. The adapter is installed before main,
         * so every subsequent connection traverses this same callback. */
        for (unsigned i = 0; i < BT_PHONE_PEERS; ++i) {
            const unsigned char *remote =
                (const void *)(uintptr_t)(BT_PHONE_REMOTE_TABLE + i * BT_PHONE_REMOTE_BYTES);
            if (remote[BT_PHONE_REMOTE_KIND_OFFSET] == BT_PHONE_REMOTE_KIND &&
                remote[BT_PHONE_REMOTE_STATE_OFFSET] == BT_PHONE_REMOTE_CONNECTED) {
                bt_phone_connected(&phones, remote + BT_PHONE_REMOTE_ADDRESS_OFFSET);
            }
        }
        cp_log_puts("bt_phone stage=reconciled");
        return;
    }
    if (kind != BT_PHONE_EVENT_CONNECT_IND && kind != BT_PHONE_EVENT_CONNECT_CNF &&
        kind != BT_PHONE_EVENT_DISCONNECT && kind != BT_PHONE_EVENT_AUTHENTICATED &&
        kind != BT_PHONE_EVENT_ENCRYPTION_CHANGE) {
        return;
    }
    uint32_t pointer;
    memcpy(&pointer, event + BT_PHONE_EVENT_REMOTE_OFFSET, sizeof(pointer));
    if (pointer < BT_PHONE_REMOTE_TABLE ||
        pointer >= BT_PHONE_REMOTE_TABLE + BT_PHONE_PEERS * BT_PHONE_REMOTE_BYTES ||
        (pointer - BT_PHONE_REMOTE_TABLE) % BT_PHONE_REMOTE_BYTES) {
        cp_log_printf("bt_phone stage=event_remote_rejected kind=%u\n", kind);
        return;
    }
    const unsigned char *remote = (const void *)(uintptr_t)pointer;
    unsigned char address[BT_PHONE_ADDRESS_BYTES];
    memcpy(address, remote + BT_PHONE_REMOTE_ADDRESS_OFFSET, sizeof(address));
    cp_log_printf("bt_phone stage=native_event kind=%u status=%u remote_state=%u mono_ms=%llu\n",
                  kind, status, remote[BT_PHONE_REMOTE_STATE_OFFSET], (unsigned long long)now_ms());
    if (kind == BT_PHONE_EVENT_DISCONNECT) {
        bt_phone_disconnected(&phones, address);
    } else if (status == BT_PHONE_STATUS_SUCCESS &&
               remote[BT_PHONE_REMOTE_KIND_OFFSET] == BT_PHONE_REMOTE_KIND) {
        bt_phone_connected(&phones, address);
    }
}
void bt_phone_callback(const unsigned char *event) __asm__(BT_PHONE_CALLBACK_SYMBOL);
void bt_phone_callback(const unsigned char *event) {
    /* Copy/dispatch before the original callback can retire/reuse the remote.
     * The native callback and its original ordering always remain in place. */
    if (enabled && event) {
        observe_event(event);
    }
    ((void (*)(const unsigned char *))(uintptr_t)BT_PHONE_CALLBACK)(event);
}

#include "bt_phone_lifecycle.h"
#include "../common/async_log.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

int bt_phone_current(const struct bt_phone_task *task) {
    return task && !__sync_fetch_and_add(&((struct bt_phone_task *)task)->cancelled, 0);
}
static int schedule(struct bt_phone_lifecycle *state) {
    if (state->active || state->stopping) {
        return 1;
    }
    for (unsigned i = 0; i < BT_PHONE_PEERS; ++i) {
        struct bt_phone_peer *peer = &state->peers[i];
        if (!peer->connected || !peer->pending) {
            continue;
        }
        if (state->tasks == BT_PHONE_TASK_LIMIT || state->generation == UINT64_MAX) {
            cp_log_puts("bt_phone stage=retention_limit");
            return 0;
        }
        struct bt_phone_task *task = calloc(1, sizeof(*task));
        if (!task) {
            return 0;
        }
        task->generation = ++state->generation;
        memcpy(task->address, peer->address, sizeof(task->address));
        state->active = task;
        int error = state->spawn(state->context, task);
        if (error) {
            state->active = NULL;
            free(task); /* No callback/thread owns it on create failure. */
            cp_log_printf("bt_phone stage=thread_create_failed error=%d\n", error);
            return 0;
        }
        task->next = state->retained;
        state->retained = task;
        ++state->tasks;
        peer->pending = 0;
        ++peer->attempts;
        cp_log_printf("bt_phone stage=thread_created generation=%llu\n",
                      (unsigned long long)task->generation);
        return 1;
    }
    return 1;
}
int bt_phone_lifecycle_init(struct bt_phone_lifecycle *state,
                            int (*spawn)(void *, struct bt_phone_task *), void *context) {
    if (!state || !spawn) {
        return 0;
    }
    memset(state, 0, sizeof(*state));
    if (pthread_mutex_init(&state->lock, NULL)) {
        return 0;
    }
    state->spawn = spawn;
    state->context = context;
    return 1;
}
int bt_phone_connected(struct bt_phone_lifecycle *state, const unsigned char *address) {
    if (!state || !address || pthread_mutex_lock(&state->lock)) {
        return 0;
    }
    struct bt_phone_peer *peer = NULL;
    for (unsigned i = 0; i < BT_PHONE_PEERS; ++i) {
        if (state->peers[i].connected &&
            !memcmp(state->peers[i].address, address, BT_PHONE_ADDRESS_BYTES)) {
            peer = &state->peers[i];
            break;
        }
    }
    if (!peer) {
        for (unsigned i = 0; i < BT_PHONE_PEERS; ++i) {
            if (!state->peers[i].connected) {
                peer = &state->peers[i];
                memcpy(peer->address, address, sizeof(peer->address));
                peer->connected = peer->pending = 1;
                peer->attempts = 0;
                break;
            }
        }
    }
    int result = peer && schedule(state);
    pthread_mutex_unlock(&state->lock);
    return result;
}
void bt_phone_disconnected(struct bt_phone_lifecycle *state, const unsigned char *address) {
    if (!state || !address || pthread_mutex_lock(&state->lock)) {
        return;
    }
    for (unsigned i = 0; i < BT_PHONE_PEERS; ++i) {
        if (!memcmp(state->peers[i].address, address, BT_PHONE_ADDRESS_BYTES)) {
            state->peers[i].connected = state->peers[i].pending = 0;
        }
    }
    if (state->active && !memcmp(state->active->address, address, BT_PHONE_ADDRESS_BYTES)) {
        __sync_lock_test_and_set(&state->active->cancelled, 1);
        cp_log_printf("bt_phone stage=disconnect generation=%llu\n",
                      (unsigned long long)state->active->generation);
    }
    pthread_mutex_unlock(&state->lock);
}
void bt_phone_stopping(struct bt_phone_lifecycle *state) {
    if (pthread_mutex_lock(&state->lock)) {
        return;
    }
    state->stopping = 1;
    if (state->active) {
        __sync_lock_test_and_set(&state->active->cancelled, 1);
    }
    memset(state->peers, 0, sizeof(state->peers));
    pthread_mutex_unlock(&state->lock);
}
/* Only the failed worker may schedule a fresh discovery after its cleanup.
 * Duplicated connect/auth events do not reset the per-connection attempt budget. */
int bt_phone_retry_open(struct bt_phone_lifecycle *state, struct bt_phone_task *task) {
    if (pthread_mutex_lock(&state->lock)) {
        return 0;
    }
    int retry = 0;
    if (state->active == task && bt_phone_current(task) && !state->stopping) {
        for (unsigned i = 0; i < BT_PHONE_PEERS; ++i) {
            struct bt_phone_peer *peer = &state->peers[i];
            if (peer->connected && peer->attempts < BT_PHONE_OPEN_ATTEMPTS &&
                !memcmp(peer->address, task->address, BT_PHONE_ADDRESS_BYTES)) {
                peer->pending = 1;
                retry = 1;
                break;
            }
        }
    }
    pthread_mutex_unlock(&state->lock);
    return retry;
}
void bt_phone_finished(struct bt_phone_lifecycle *state, struct bt_phone_task *task) {
    if (pthread_mutex_lock(&state->lock)) {
        return;
    }
    if (state->active == task) {
        __sync_lock_test_and_set(&task->cancelled, 1);
        state->active = NULL;
        cp_log_printf("bt_phone stage=thread_finished generation=%llu\n",
                      (unsigned long long)task->generation);
        schedule(state);
    }
    pthread_mutex_unlock(&state->lock);
}
void bt_phone_resumed(struct bt_phone_lifecycle *state) {
    if (pthread_mutex_lock(&state->lock)) {
        return;
    }
    state->stopping = 0;
    pthread_mutex_unlock(&state->lock);
}
int bt_phone_lifecycle_dispose(struct bt_phone_lifecycle *state) {
    if (state->active) {
        return 0;
    }
    while (state->retained) {
        struct bt_phone_task *next = state->retained->next;
        free(state->retained);
        state->retained = next;
    }
    return !pthread_mutex_destroy(&state->lock);
}

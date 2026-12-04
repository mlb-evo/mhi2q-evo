#ifndef BT_PHONE_LIFECYCLE_H
#define BT_PHONE_LIFECYCLE_H
#include <pthread.h>
#include <stdint.h>

enum {
    BT_PHONE_ADDRESS_BYTES = 6,
    BT_PHONE_PEERS = 4,
    BT_PHONE_TASK_LIMIT = 64,
    BT_PHONE_OPEN_ATTEMPTS = 3
};
struct bt_phone_task {
    unsigned char address[BT_PHONE_ADDRESS_BYTES];
    uint64_t generation;
    volatile unsigned cancelled;
    struct bt_phone_task *next;
};
struct bt_phone_peer {
    unsigned char address[BT_PHONE_ADDRESS_BYTES];
    unsigned connected, pending, attempts;
};
struct bt_phone_lifecycle {
    pthread_mutex_t lock;
    struct bt_phone_peer peers[BT_PHONE_PEERS];
    struct bt_phone_task *active, *retained;
    uint64_t generation;
    unsigned tasks, stopping;
    int (*spawn)(void *, struct bt_phone_task *);
    void *context;
};
int bt_phone_lifecycle_init(struct bt_phone_lifecycle *, int (*)(void *, struct bt_phone_task *),
                            void *);
int bt_phone_connected(struct bt_phone_lifecycle *, const unsigned char *);
void bt_phone_disconnected(struct bt_phone_lifecycle *, const unsigned char *);
void bt_phone_stopping(struct bt_phone_lifecycle *);
void bt_phone_resumed(struct bt_phone_lifecycle *);
int bt_phone_current(const struct bt_phone_task *);
int bt_phone_retry_open(struct bt_phone_lifecycle *, struct bt_phone_task *);
void bt_phone_finished(struct bt_phone_lifecycle *, struct bt_phone_task *);
/* Tests/process shutdown only, after every created thread has finished. Native
 * callback storage uses the same bounded process-lifetime retention policy. */
int bt_phone_lifecycle_dispose(struct bt_phone_lifecycle *);
#endif

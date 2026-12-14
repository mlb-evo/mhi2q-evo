#include "p5092_entry_adapter.h"
#include "media_image.h"
#include "entry_protocol.h"
#include "../common/async_log.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>
#include "p5092_media_gates.h"

/* No code patches: these are relocated, writable data slots in the pinned ELF. */
enum {
    FP_IMPL_PLAY_SLOT = 0x6cc008,
    FP_IMPL_PLAY = 0x268b28,
    FP_NOTIFY_ERROR_SLOT = 0x6cc0ac,
    FP_NOTIFY_ERROR_THUNK = 0x265a14,
    /* The secondary listener is at +0x24, the active service at +0x68. */
    FP_LISTENER_SERVICE = 0x68 - 0x24,
    FP_ERROR_REPORT_LIMIT = 64,
    FP_FQN_EMPTY = 0x33061c,
    FP_STRING_CREATE = 0x15f7f0,
    FP_STRING_CREATE_ASCII = 0x15f400,
    FP_STRING_ENCODING = 3,
    FP_STRING_COPY = 0x15f8b0,
    FP_STRING_DROP = 0x15f700,
    FP_FQN_REPLY = 0x3329d8,
    FP_COMPLETE_REQUEST = 0x33145c
};
static struct fp_entry_lookup lookup;
static int report_fd = -1;
static unsigned play_reports;
static pthread_mutex_t lookup_mutex = PTHREAD_MUTEX_INITIALIZER;
struct reply_snapshot {
    void *bus;
    int client, ready, fence;
    uint64_t id, counter;
    struct fp_native_string url;
};
/* Only accessed under lookup_mutex, never retained across the query call. */
static struct reply_snapshot *pending_reply;

static void snapshot_reply(void *bus, int client, uint64_t id, const struct fp_native_string *url) {
    void (*copy)(struct fp_native_string *, const struct fp_native_string *) =
        (void (*)(struct fp_native_string *, const struct fp_native_string *))FP_STRING_COPY;
    pending_reply->bus = bus;
    pending_reply->client = client;
    pending_reply->id = id;
    copy(&pending_reply->url, url);
    pending_reply->ready = pending_reply->url.storage && pending_reply->url.value;
}
static void snapshot_fence(void *bus, int client, uint64_t request, uint64_t counter) {
    pending_reply->bus = bus;
    pending_reply->client = client;
    pending_reply->id = request;
    pending_reply->counter = counter;
    pending_reply->fence = 1;
}
static const struct fp_lookup_ops ops = {
    (void (*)(struct fp_native_string *, const void *))FP_STRING_CREATE,
    (void (*)(struct fp_native_string *))FP_STRING_DROP, snapshot_reply, snapshot_fence};

static uint32_t play(void *implementation, const void *descriptor, int start) {
    uint32_t (*original)(void *, const void *, int) =
        (uint32_t(*)(void *, const void *, int))FP_IMPL_PLAY;
    unsigned report = 0;
    uint32_t result;
    if (pthread_mutex_lock(&lookup_mutex) == 0) {
        if (fp_p5092_capture(&lookup, &ops, implementation, descriptor) && report_fd >= 0 &&
            play_reports < 32) {
            report = ++play_reports;
        }
        pthread_mutex_unlock(&lookup_mutex);
    }
    result = original(implementation, descriptor, start);
    /* 0x268bc8 returns a pointer on submission, never log its address.
     * This observes the command queue only, not a decoded frame. */
    if (report) {
        cp_log_printf("[media-entry] cinemo_play seq=%u start=%u submitted=%u\n", report,
                      start != 0, result != 0);
    }
    return result;
}
/* NotifyPlayError enters through the secondary interface. Pass the original
 * listener to the stock adjusting thunk exactly once, even without a logger.
 * Read the service match before forwarding, never dereference it afterwards. */
static void notify_play_error(const void *listener, uint32_t service, uint32_t error) {
    static pthread_mutex_t report_mutex = PTHREAD_MUTEX_INITIALIZER;
    static unsigned reports;
    void (*original)(const void *, uint32_t, uint32_t) =
        (void (*)(const void *, uint32_t, uint32_t))FP_NOTIFY_ERROR_THUNK;
    uint32_t active;
    memcpy(&active, (const unsigned char *)listener + FP_LISTENER_SERVICE, sizeof(active));
    original(listener, service, error);
    if (report_fd >= 0 && pthread_mutex_trylock(&report_mutex) == 0) {
        unsigned seq = reports < FP_ERROR_REPORT_LIMIT ? ++reports : 0;
        pthread_mutex_unlock(&report_mutex);
        if (seq) {
            cp_log_printf("[media-entry] NotifyPlayError seq=%u code=%u service_match=%u\n", seq,
                          (unsigned)error, (unsigned)(active == service));
        }
    }
}

static void reply_fully_qualified_name(const void *state, int client) {
    struct reply_snapshot reply = {0};
    void (*send)(void *, int, uint64_t, const struct fp_native_string *) =
        (void (*)(void *, int, uint64_t, const struct fp_native_string *))FP_FQN_REPLY;
    if (pthread_mutex_lock(&lookup_mutex) != 0) {
        return;
    }
    pending_reply = &reply;
    fp_p5092_query(&lookup, &ops, state, client);
    pending_reply = NULL;
    pthread_mutex_unlock(&lookup_mutex);
    if (reply.fence) {
        static const char digits[] = "0123456789abcdef";
        char text[FP_ENTRY_FENCE_TEXT_BYTES];
        size_t i;
        void (*create)(struct fp_native_string *, const char *, int) =
            (void (*)(struct fp_native_string *, const char *, int))FP_STRING_CREATE_ASCII;
        for (i = 0; i < FP_ENTRY_FENCE_HEX_BYTES; i++) {
            text[i] = digits[(reply.counter >>
                              ((FP_ENTRY_FENCE_HEX_BYTES - 1 - i) * FP_ENTRY_FENCE_HEX_BITS)) &
                             FP_ENTRY_FENCE_HEX_MASK];
        }
        text[FP_ENTRY_FENCE_HEX_BYTES] = 0;
        create(&reply.url, text, FP_STRING_ENCODING);
        reply.ready = reply.url.storage && reply.url.value;
    }
    /* Never invoke the DSI listener under the cache mutex. The local shared
     * string copy survives another track replacing the cached tuple. */
    if (reply.ready) {
        send(reply.bus, reply.client, reply.id, &reply.url);
    }
    if (reply.url.storage || reply.url.value) {
        ops.drop_string(&reply.url);
    }
}

static void fully_qualified_name(const void *state, int client) {
    uint64_t id, current_id;
    const void *event = fp_p5092_active_fqn(state, client, &id);
    void (*complete)(const void *, unsigned) =
        (void (*)(const void *, unsigned))FP_COMPLETE_REQUEST;
    reply_fully_qualified_name(state, client);
    /* As in the stock FQN handler, retire even a silent miss. A synchronous
     * listener may have advanced the queue while the cache was unlocked. */
    if (event && fp_p5092_active_fqn(state, client, &current_id) == event && current_id == id) {
        complete(state, FP_REQUEST_FQN);
    }
}

__attribute__((constructor)) static void initialize(void) {
    size_t i;
    /* One constructor report per boot, independent of MediaLauncher stderr.
     * O_EXCL never follows a pre-existing path. Preserve the stock stderr
     * fallback when the boot-local report cannot be created. */
    int log_fd = open("/tmp/carplay_media_hook.log", O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (log_fd >= 0 && fcntl(log_fd, F_SETFD, FD_CLOEXEC) < 0) {
        close(log_fd);
        log_fd = -1;
    }
    if (cp_log_start(log_fd >= 0 ? log_fd : STDERR_FILENO, "media-entry")) {
        if (log_fd >= 0) {
            close(log_fd);
        }
        return;
    }
    cp_log_printf("[media-entry] constructor pid=%ld report_file=%u\n", (long)getpid(),
                  log_fd >= 0);
    /* Refuse inherited preloads in helpers before dereferencing any fixed VA. */
    if ((uintptr_t)dlsym(RTLD_DEFAULT, "_ZTVN5media18DSIMediaPlayerImplE") != 0x6d5bc0 ||
        (uintptr_t)dlsym(RTLD_DEFAULT, "_ZTVN5media13tpAbstraction20CTPAbstractionCinemoE") !=
            0x6cbff0) {
        cp_log_puts("[media-entry] refused: process symbols");
        goto done;
    }
    if (!fp_media_image_matches("/mnt/app/eso/bin/apps/media", fp_image_sha512,
                                FP_MEDIA_IMAGE_BYTES)) {
        cp_log_puts("[media-entry] refused: image identity");
        goto done;
    }
    for (i = 0; i < sizeof(fp_memory_gates) / sizeof(fp_memory_gates[0]); i++) {
        const struct fp_memory_gate *gate = &fp_memory_gates[i];
        if (memcmp((const void *)gate->address, gate->bytes, gate->size)) {
            cp_log_puts("[media-entry] refused: memory fingerprint");
            goto done;
        }
    }
    if (*(const uintptr_t *)FP_NOTIFY_ERROR_SLOT != FP_NOTIFY_ERROR_THUNK) {
        cp_log_puts("[media-entry] refused: NotifyPlayError vtable");
        goto done;
    }
    if (*(const uintptr_t *)FP_IMPL_PLAY_SLOT != FP_IMPL_PLAY) {
        cp_log_puts("[media-entry] refused: play vtable");
        goto done;
    }
    for (i = 0; i < sizeof(fp_fqn_slots) / sizeof(fp_fqn_slots[0]); i++) {
        if (*(const uintptr_t *)fp_fqn_slots[i] != FP_FQN_EMPTY) {
            cp_log_puts("[media-entry] refused: FQN vtable");
            goto done;
        }
    }
    /* All gates precede every store. Constructor-time installation only;
     * there is no supported dlopen/dlclose or runtime unpatch operation. */
    *(volatile uintptr_t *)FP_NOTIFY_ERROR_SLOT = (uintptr_t)notify_play_error;
    *(volatile uintptr_t *)FP_IMPL_PLAY_SLOT = (uintptr_t)play;
    for (i = 0; i < sizeof(fp_fqn_slots) / sizeof(fp_fqn_slots[0]); i++) {
        *(volatile uintptr_t *)fp_fqn_slots[i] = (uintptr_t)fully_qualified_name;
    }
    __sync_synchronize();
    cp_log_puts("[media-entry] vtable hook installed; live operation unvalidated");
    if (log_fd >= 0) {
        report_fd = log_fd;
        return;
    }
done:
    cp_log_stop();
    if (log_fd >= 0) {
        close(log_fd);
    }
}

__attribute__((destructor)) static void shutdown_report(void) {
    if (report_fd >= 0) {
        cp_log_stop();
        close(report_fd);
        report_fd = -1;
    }
}

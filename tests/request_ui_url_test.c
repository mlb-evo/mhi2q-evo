#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include "../src/carplay_manager/dsicarplay/native_unicode.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct wd_adapter {
    void **vtable;
    struct dsicarplay_provider *d;
};
struct source_text {
    const char *bytes;
    uint32_t length;
};
static unsigned destroyed;
static void utf8(void *out, const void *source) {
    const struct source_text *text = source;
    const void *reference = &text->bytes;
    unsigned char *p = out;
    memset(p, 0, WCP_UNICODE_BYTES);
    p[WCP_UNICODE_FLAGS_OFFSET] = WCP_UNICODE_REFERENCE_FLAG;
    memcpy(p + WCP_UNICODE_LENGTH_OFFSET, &text->length, sizeof(text->length));
    memcpy(p + WCP_UNICODE_STORAGE_OFFSET, &reference, sizeof(reference));
}
static void destroy(void *text) {
    (void)text;
    ++destroyed;
}
static unsigned caller_id(struct dsicarplay_provider *d, const struct wd_proxy *proxy) {
    return proxy == &d->clients[0].proxy ? d->clients[0].id : 0;
}
static int copy_text(struct dsicarplay_provider *d, const struct wd_shared *shared, char *out,
                     size_t capacity) {
    (void)d;
    if (!shared || !shared->pointer) {
        out[0] = 0;
        return 1;
    }
    const struct wcp_unicode_api api = {utf8, destroy};
    size_t length;
    return wcp_unicode_copy(&api, shared->pointer, out, capacity, &length);
}
#include "../src/carplay_manager/dsicarplay/dsicarplay_ui_native.h"

static void submit(struct wd_adapter *adapter, const struct wd_proxy *proxy, const char *text,
                   size_t length) {
    struct source_text source = {text, (uint32_t)length};
    struct wd_shared shared = {0};
    shared.pointer = text ? &source : NULL;
    request_ui_url(adapter, &shared, proxy);
}
static void save(const char *directory, const char *name, const struct dm_request *q) {
    struct bp_writer *w = malloc(sizeof(*w));
    size_t n;
    char path[1024];
    assert(w && dm_encode(w, q, &n));
    assert(snprintf(path, sizeof(path), "%s/%s", directory, name) < (int)sizeof(path));
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(w->bytes, 1, n, f) == n && !fclose(f));
    free(w);
}
int main(int argc, char **argv) {
    assert(argc == 2);
    char path[] = "/tmp/request-ui-url.XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && !unlink(path) && !cp_log_start(fd, "TEST"));
    struct dsicarplay_provider *d = dsicarplay_start_extended(NULL, 1, NULL);
    assert(d);
    d->clients[0].id = 17;
    const struct wd_proxy *proxy = &d->clients[0].proxy;
    struct wd_adapter adapter = {NULL, d};
    const char *number = "tel:+37112345678";
    submit(&adapter, proxy, number, strlen(number));
    assert(!d->count && d->clients[0].error[DM_COMMAND_UI_URL] & (1u << WD_ERR_SESSION_NOT_READY));
    assert(d->clients[0].failures[DM_COMMAND_UI_URL][WD_ERR_SESSION_NOT_READY].request_type ==
           1015);
    dsicarplay_session(d, 1);
    char mutable[64];
    strcpy(mutable, number);
    submit(&adapter, proxy, mutable, strlen(mutable));
    memset(mutable, 'x', sizeof(mutable));
    struct dm_request q;
    assert(dsicarplay_take(d, &q) && q.kind == DM_COMMAND_UI_URL && q.client == 17 &&
           q.url_present && !strcmp(q.url, number));
    save(argv[1], "url-tel", &q);
    submit(&adapter, proxy, "maps:Москва", strlen("maps:Москва"));
    assert(dsicarplay_take(d, &q));
    save(argv[1], "url-utf8", &q);
    submit(&adapter, proxy, "", 0);
    assert(dsicarplay_take(d, &q) && q.url_present && !q.url[0]);
    save(argv[1], "url-empty", &q);
    submit(&adapter, proxy, NULL, 0);
    assert(dsicarplay_take(d, &q) && !q.url_present);
    save(argv[1], "url-null", &q);
    char limit[DM_UI_URL_BYTES];
    memset(limit, 'a', sizeof(limit));
    submit(&adapter, proxy, limit, sizeof(limit) - 1);
    assert(dsicarplay_take(d, &q) && strlen(q.url) == sizeof(limit) - 1);
    save(argv[1], "url-limit", &q);
    submit(&adapter, proxy, limit, sizeof(limit));
    submit(&adapter, proxy, "\xc0\xaf", 2);      /* Invalid UTF-8. */
    submit(&adapter, proxy, "tel:\0hidden", 11); /* No silent truncation. */
    assert(!d->count && d->clients[0].error[DM_COMMAND_UI_URL] & (1u << WD_ERR_INVALID_ARGUMENTS));
    submit(&adapter, NULL, number, strlen(number));
    assert(!d->count);
    q.url_present = 1;
    memset(q.url, 'a', sizeof(q.url));
    assert(!dm_validate(&q));
    q.url[0] = '\xc0';
    q.url[1] = 0;
    assert(!dm_validate(&q));
    assert(dm_request_type(DM_COMMAND_UI_URL) == 1015);
    for (unsigned i = 0; i < DM_QUEUE_CAPACITY; ++i) {
        submit(&adapter, proxy, number, strlen(number));
    }
    submit(&adapter, proxy, number, strlen(number));
    assert(d->count == DM_QUEUE_CAPACITY &&
           d->clients[0].error[DM_COMMAND_UI_URL] & (1u << WD_ERR_QUEUE_FULL));
    dsicarplay_session(d, 0);
    dsicarplay_session(d, 1);
    assert(!dsicarplay_take(d, &q)); /* Reconnect cannot replay an old dial. */
    dsicarplay_close(d);
    assert(destroyed);
    cp_log_stop();
    char log[32768];
    assert(lseek(fd, 0, SEEK_SET) == 0);
    ssize_t n = read(fd, log, sizeof(log) - 1);
    assert(n > 0);
    log[n] = 0;
    assert(strstr(log, "name=requestUI2") && !strstr(log, number) && !strstr(log, "maps:"));
    close(fd);
    return 0;
}

#include "../src/hook_smartphone_integrator/child_reply.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct si_callback_gate gate;
static struct si_child_reply old_reply, replacement, provisional;
static struct si_child_reply *current;
static struct si_callback_source identity;
static enum si_callback_kind kinds[32];
static uint32_t firsts[32], seconds[32];
static unsigned calls;
static void stock(void *context, enum si_callback_kind kind, uint32_t first, uint32_t second) {
    (void)context;
    (void)kind;
    (void)first;
    (void)second;
    assert(0);
}
static int wake(void *context) {
    (void)context;
    return 1;
}
static int validate(void *context, const struct si_callback_source *source,
                    enum si_callback_kind kind, uint64_t registration) {
    (void)context;
    return si_child_reply_validate(current, source, kind, registration);
}
static void owned(void *context, const struct si_callback_source *source,
                  enum si_callback_kind kind, uint32_t first, uint32_t second) {
    (void)context;
    assert(pthread_equal(gate.event_thread, pthread_self()));
    assert(source->launch == identity.launch && source->revision == identity.revision);
    assert(calls < sizeof(kinds) / sizeof(kinds[0]));
    kinds[calls] = kind;
    firsts[calls] = first;
    seconds[calls++] = second;
}
static void *foreign_callbacks(void *context) {
    struct si_child_reply *s = context;
    s->lifecycle.vtable->alive(&s->lifecycle, (void *)300, NULL);
    s->reply.vtable->watchdog(&s->reply, (int16_t)0x8001, 1);
    s->reply.vtable->flush(&s->reply, 1);
    s->reply.vtable->metadata(&s->reply, NULL);
    return NULL;
}
int main(void) {
    const struct si_callback_api api = {stock, wake, NULL};
    /* Independent native vtable layout checks, not generated from implementation. */
    assert(offsetof(struct si_child_reply_vtable, state) == 0);
    assert(offsetof(struct si_child_reply_vtable, metadata) == sizeof(void *) * 1);
    assert(offsetof(struct si_child_reply_vtable, watchdog) == sizeof(void *) * 2);
    assert(offsetof(struct si_child_reply_vtable, flush) == sizeof(void *) * 3);
    assert(offsetof(struct si_child_reply_vtable, teardown) == sizeof(void *) * 4);
    assert(offsetof(struct si_child_reply_vtable, restart) == sizeof(void *) * 5);
    assert(offsetof(struct si_child_reply_vtable, destruct) == sizeof(void *) * 8);
    assert(sizeof(struct si_child_reply_vtable) == sizeof(void *) * 10);
    assert(sizeof(struct si_child_lifecycle_vtable) == sizeof(void *) * 4);
    char log_path[] = "/tmp/si-child-reply-log.XXXXXX";
    int log_fd = mkstemp(log_path);
    assert(log_fd >= 0 && !unlink(log_path));
    assert(!cp_log_start(log_fd, "reply-test"));
    assert(si_callback_gate_init(&gate, &api));
    assert(si_callback_gate_set_owned(&gate, owned, NULL));
    assert(si_callback_gate_set_registration_validator(&gate, validate, NULL));
    assert(si_callback_gate_advance_mode(&gate, SI_CALLBACK_OWNER_SI_CHILD, 42));
    assert(si_callback_gate_bind_source(&gate, 100, 0));
    assert(si_callback_gate_capture_source(&gate, 100, &identity));
    current = &old_reply;
    assert(si_child_reply_init(current, &gate, &identity, 1));
    assert(si_child_reply_bind(current, 300));
    assert(!si_child_reply_bind(current, 301));
    current->reply.vtable->state(&current->reply, 1);
    assert(si_callback_gate_drain(&gate) && !calls); /* Before proxyAlive. */
    current->lifecycle.vtable->alive(&current->lifecycle, (void *)301, NULL);
    assert(!gate.count);
    pthread_t producer;
    assert(!pthread_create(&producer, NULL, foreign_callbacks, current));
    assert(!pthread_join(producer, NULL));
    assert(!calls && si_callback_gate_drain(&gate) && calls == 3);
    assert(kinds[0] == SI_CALLBACK_APP_STATE && firsts[0] == 2);
    assert(kinds[1] == SI_CALLBACK_WATCHDOG && firsts[1] == 0xffff8001u && seconds[1] == 1);
    assert(kinds[2] == SI_CALLBACK_LOGS_WRITTEN && firsts[2] == 1);
    assert(current->metadata_seen == 1);
    const unsigned converted[] = {0, 5, 11, 3, 7, 10, 12};
    unsigned i, before = calls;
    for (i = 0; i < 7; i++)
        current->reply.vtable->state(&current->reply, i);
    assert(si_callback_gate_drain(&gate) && calls == before + 7);
    for (i = 0; i < 7; i++)
        assert(firsts[before + i] == converted[i]);
    /* Loss rejects positive reports already queued on this same registration. */
    before = calls;
    current->reply.vtable->state(&current->reply, 1);
    current->lifecycle.vtable->lost(&current->lifecycle, (void *)300, NULL);
    current->reply.vtable->teardown(&current->reply);
    current->reply.vtable->restart(&current->reply);
    assert(si_callback_gate_drain(&gate) && calls == before + 3);
    assert(kinds[before] == SI_CALLBACK_CHILD_PROXY_LOST);
    assert(kinds[before + 1] == SI_CALLBACK_CHILD_TEARDOWN);
    assert(kinds[before + 2] == SI_CALLBACK_CHILD_RESTART);
    /* Old context remains allocated even after retirement/native pointer reuse. */
    current->reply.vtable->restart(&current->reply);
    si_child_reply_retire(current);
    assert(si_callback_gate_drain(&gate) && calls == before + 3);
    assert(si_child_reply_drained(current));
    si_callback_gate_retire_source(&gate, 100);
    assert(si_callback_gate_bind_source(&gate, 100, 0));
    assert(si_callback_gate_capture_source(&gate, 100, &identity));
    current = &replacement;
    assert(si_child_reply_init(current, &gate, &identity, 2));
    assert(si_child_reply_bind(current, 300));
    old_reply.reply.vtable->state(&old_reply.reply, 1);
    old_reply.lifecycle.vtable->alive(&old_reply.lifecycle, (void *)300, NULL);
    current->lifecycle.vtable->alive(&current->lifecycle, (void *)300, NULL);
    current->reply.vtable->state(&current->reply, 1);
    before = calls;
    assert(si_callback_gate_drain(&gate) && calls == before + 2);
    assert(firsts[before] == 2 && firsts[before + 1] == 5);
    current->reply.vtable->destruct(&current->reply);
    assert(si_child_reply_drained(current));
    /* COMM can call alive during constructor, before its outer Proxy is returned.
     * The provisional observation must match the actual later binding. */
    current = &provisional;
    assert(si_child_reply_init(current, &gate, &identity, 3));
    current->lifecycle.vtable->alive(&current->lifecycle, (void *)400, NULL);
    assert(!si_child_reply_bind(current, 401));
    assert(si_child_reply_bind(current, 400));
    before = calls;
    assert(si_callback_gate_drain(&gate) && calls == before + 1);
    si_child_reply_retire(current);
    assert(si_child_reply_drained(current));
    si_callback_gate_retire_source(&gate, 100);
    assert(si_callback_gate_child_drained(&gate));
    /* No live COMM objects in this fixture; all foreign calls already joined. */
    assert(!pthread_mutex_destroy(&old_reply.mutex));
    assert(!pthread_mutex_destroy(&replacement.mutex));
    assert(!pthread_mutex_destroy(&provisional.mutex));
    assert(!pthread_mutex_destroy(&gate.mutex));
    cp_log_stop();
    char diagnostics[32768];
    assert(lseek(log_fd, 0, SEEK_SET) == 0);
    ssize_t size = read(log_fd, diagnostics, sizeof(diagnostics) - 1);
    assert(size > 0 && size < (ssize_t)sizeof(diagnostics) - 1);
    diagnostics[size] = 0;
    assert(strstr(diagnostics, "COMM lifecycle event=alive"));
    assert(strstr(diagnostics, "accepted=0 retired=0 present=1 bound=1 native_match=0"));
    assert(strstr(diagnostics, "accepted=1 retired=0 present=1 bound=1 native_match=1"));
    assert(strstr(diagnostics, "COMM lifecycle event=lost"));
    assert(strstr(diagnostics, "COMM queue launch="));
    assert(strstr(diagnostics, "COMM validate launch="));
    assert(strstr(diagnostics, "kind=2 accepted=0 retired=0 bound=1 alive=0"));
    assert(strstr(diagnostics, "kind=2 accepted=1 retired=0 bound=1 alive=1"));
    assert(!close(log_fd));
    return 0;
}

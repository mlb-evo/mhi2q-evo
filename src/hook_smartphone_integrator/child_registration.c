#include "child_registration.h"
#include "native_owner.h"
#include "../common/smartphone_app_protocol.h"
#include "../common/async_log.h"
#include <string.h>

static void *native_pointer(const void *object, size_t offset) {
    uint32_t address;
    memcpy(&address, (const unsigned char *)object + offset, sizeof(address));
    return (void *)(uintptr_t)address;
}
/* Reply instances are allocated by COMM and may differ after registration.
 * Reply ownership is checked by vtable, implementation, listener and slots;
 * only the target CarPlay service instance is a fixed protocol selector. */
static int carplay_service_instance(const void *proxy) {
    uint32_t proxy_id;
    memcpy(&proxy_id, (const unsigned char *)proxy + SI_REGISTRATION_PROXY_INSTANCE_OFFSET,
           sizeof(proxy_id));
    return proxy_id == CP_SMARTPHONE_SERVICE_INSTANCE;
}
static int on_si(const struct si_child_registration *r) {
    return r && r->scheduler && pthread_equal(r->scheduler->event_thread, pthread_self());
}
int si_child_registration_open(struct si_child_registration *r, struct si_callback_gate *gate,
                               struct si_native_scheduler *scheduler,
                               const struct si_callback_source *identity, uint64_t serial,
                               const struct si_child_registration_api *api, const void *factory,
                               uint32_t *slot) {
    if (UINTPTR_MAX != UINT32_MAX || !r || r->phase != SI_REGISTRATION_EMPTY || !gate ||
        !scheduler || !pthread_equal(scheduler->event_thread, pthread_self()) || !identity ||
        identity->app != SI_OWNER_APP_CARPLAY || !serial || !api || !api->construct ||
        !api->unregister_service || !api->connect || !api->disconnect || !api->release ||
        !api->proxy_vtable || !api->service_vtable || !factory || !slot || *slot ||
        !si_callback_gate_matches_source(gate, identity)) {
        return 0;
    }
    r->scheduler = scheduler;
    r->gate = gate;
    r->private_reply = 1;
    r->native = *api;
    r->borrowed_slot = slot;
    r->phase = SI_REGISTRATION_CONSTRUCTING;
    if (!si_child_native_lifetime_init(&r->lifetime, si_native_scheduler_wake, scheduler) ||
        !si_child_reply_init(&r->reply, gate, identity, serial)) {
        r->fault = 1;
        return 0;
    }
    /* Provisional synchronous native alive is queued with immutable identity;
     * bind below must confirm it is from this exact newly constructed proxy. */
    cp_log_printf("[si-child] COMM registration construct launch=%llu revision=%llu "
                  "registration=%llu instance=%u\n",
                  (unsigned long long)identity->launch, (unsigned long long)identity->revision,
                  (unsigned long long)serial, CP_SMARTPHONE_SERVICE_INSTANCE);
    api->construct(r->wrapper, CP_SMARTPHONE_SERVICE_INSTANCE, &r->reply.reply, factory,
                   &r->reply.lifecycle);
    r->proxy = native_pointer(r->wrapper, SI_REGISTRATION_PROXY_OFFSET);
    if (!r->proxy)
        goto fault;
    r->service =
        native_pointer(r->proxy, SI_REGISTRATION_PROXY_REPLY_OFFSET + SI_REGISTRATION_PROXY_OFFSET);
    if (!r->service || !carplay_service_instance(r->proxy) ||
        native_pointer(r->proxy, SI_REGISTRATION_PROXY_LISTENER_OFFSET) != &r->reply.lifecycle ||
        native_pointer(r->service, SI_REGISTRATION_SERVICE_IMPL_OFFSET) != &r->reply.reply ||
        !si_child_native_lifetime_attach(&r->lifetime, r->proxy, r->service, api->proxy_vtable,
                                         api->service_vtable) ||
        !si_child_reply_bind(&r->reply, (uintptr_t)r->proxy))
        goto fault;
    if (*slot)
        goto fault; /* Foreign replacement during native construction stays intact. */
    *slot = (uint32_t)(uintptr_t)r->wrapper;
    r->phase = SI_REGISTRATION_OPEN;
    cp_log_printf("[si-child] COMM registration open launch=%llu revision=%llu registration=%llu\n",
                  (unsigned long long)identity->launch, (unsigned long long)identity->revision,
                  (unsigned long long)serial);
    /* Stock registry calls connect separately after construction. Install our
     * binding/slot first so a synchronous native notification is owned. */
    int result = api->connect(r->wrapper);
    cp_log_printf("[si-child] COMM connect launch=%llu revision=%llu registration=%llu result=%d\n",
                  (unsigned long long)identity->launch, (unsigned long long)identity->revision,
                  (unsigned long long)serial, result);
    /* Keep a valid registration disposable when the connection request fails. */
    return result == SI_REGISTRATION_CONNECT_OK;
fault:
    si_child_reply_retire(&r->reply);
    r->fault = 1;
    cp_log_puts("[si-child] private registration construction mismatch; retaining source\n");
    return 0;
}
int si_child_registration_adopt_original(struct si_child_registration *r,
                                         struct si_callback_gate *gate,
                                         struct si_native_scheduler *scheduler,
                                         uint32_t *original_slot, uint32_t *slot,
                                         const struct si_child_registration_api *api,
                                         const struct si_original_registration_api *copy,
                                         const void *listener, const void *reply) {
    uint32_t empty[SI_REGISTRATION_NATIVE_WORDS] = {0};
    if (UINTPTR_MAX != UINT32_MAX || !r || r->phase != SI_REGISTRATION_EMPTY || !gate ||
        !scheduler || !pthread_equal(scheduler->event_thread, pthread_self()) ||
        !pthread_equal(gate->event_thread, pthread_self()) ||
        gate->mode != SI_CALLBACK_OWNER_SI_CHILD || gate->source || !original_slot ||
        !*original_slot || !slot || (*slot && *slot != *original_slot) || !api ||
        !api->unregister_service || !api->disconnect || !api->release || !api->proxy_vtable ||
        !api->service_vtable || !copy || !copy->copy_proxy || !copy->empty_proxy ||
        !copy->assign_reference || !copy->destroy_proxy || !listener || !reply)
        return 0;
    r->scheduler = scheduler;
    r->gate = gate;
    r->native = *api;
    r->borrowed_slot = slot;
    r->original_slot = original_slot;
    r->original_wrapper = (void *)(uintptr_t)*original_slot;
    r->proxy = native_pointer(r->original_wrapper, SI_REGISTRATION_PROXY_OFFSET);
    if (!r->proxy)
        return 0;
    r->service =
        native_pointer(r->proxy, SI_REGISTRATION_PROXY_REPLY_OFFSET + SI_REGISTRATION_PROXY_OFFSET);
    if (!r->service || !carplay_service_instance(r->proxy) ||
        native_pointer(r->proxy, SI_REGISTRATION_PROXY_LISTENER_OFFSET) != listener ||
        native_pointer(r->service, SI_REGISTRATION_SERVICE_IMPL_OFFSET) != reply ||
        native_pointer(r->proxy, 0) != api->proxy_vtable ||
        native_pointer(r->service, 0) != api->service_vtable)
        return 0;
    r->original_vtable = *(const uint32_t *)r->original_wrapper;
    r->phase = SI_REGISTRATION_CONSTRUCTING;
    copy->copy_proxy(r->wrapper, r->original_wrapper);
    if (native_pointer(r->wrapper, SI_REGISTRATION_PROXY_OFFSET) != r->proxy ||
        !si_child_native_lifetime_init(&r->lifetime, si_native_scheduler_wake, scheduler) ||
        !si_child_native_lifetime_attach(&r->lifetime, r->proxy, r->service, api->proxy_vtable,
                                         api->service_vtable))
        goto original_fault;
    if (*original_slot != (uint32_t)(uintptr_t)r->original_wrapper ||
        (*slot && *slot != (uint32_t)(uintptr_t)r->original_wrapper))
        goto original_fault;
    *slot = 0;
    copy->empty_proxy(empty);
    copy->assign_reference(r->original_wrapper, empty);
    copy->destroy_proxy(empty);
    if (native_pointer(r->original_wrapper, SI_REGISTRATION_PROXY_OFFSET))
        goto original_fault;
    r->phase = SI_REGISTRATION_OPEN;
    return 1;
original_fault:
    r->fault = 1;
    cp_log_puts("[si-child] original registration transfer conflict; retaining references\n");
    return 0;
}
int si_child_registration_retire(struct si_child_registration *r) {
    if (!on_si(r) || r->phase == SI_REGISTRATION_EMPTY || r->phase == SI_REGISTRATION_DISPOSED)
        return 0;
    if (r->released)
        return !r->fault;
    /* If attach failed, neither layout nor closure is safe to assume. Retain
     * the native references and receiver; the owner quarantines this launch. */
    if (!r->lifetime.attached)
        return 0;
    if (r->private_reply)
        si_child_reply_retire(&r->reply);
    int original_valid =
        !r->original_slot || (*r->original_slot == (uint32_t)(uintptr_t)r->original_wrapper &&
                              !native_pointer(r->original_wrapper, SI_REGISTRATION_PROXY_OFFSET));
    if (!original_valid)
        r->fault = 1;
    if (*r->borrowed_slot == (uint32_t)(uintptr_t)r->wrapper ||
        (r->original_wrapper && original_valid &&
         *r->borrowed_slot == (uint32_t)(uintptr_t)r->original_wrapper))
        *r->borrowed_slot = 0;
    else if (*r->borrowed_slot) {
        r->fault = 1;
        cp_log_puts("[si-child] borrowed proxy slot replaced; preserving foreign owner\n");
    }
    r->phase = SI_REGISTRATION_RETIRING;
    r->released = 1; /* Native release may synchronously complete both D0s. */
    r->native.unregister_service((unsigned char *)r->proxy + SI_REGISTRATION_PROXY_REPLY_OFFSET);
    r->native.disconnect(r->wrapper);
    r->native.release(r->wrapper);
    /* Do not read proxy/service native storage after release. */
    return !r->fault;
}
int si_child_registration_poll(struct si_child_registration *r) {
    if (!on_si(r) || r->fault || !r->released)
        return 0;
    if ((r->phase != SI_REGISTRATION_RETIRING && r->phase != SI_REGISTRATION_CLOSED) ||
        !si_child_native_lifetime_closed(&r->lifetime) ||
        (r->private_reply && !si_child_reply_drained(&r->reply)))
        return 0;
    if (!r->fence && !si_native_scheduler_fence(r->scheduler, &r->fence)) {
        r->fault = 1;
        return 0;
    }
    enum si_native_fence_status status = si_native_scheduler_fence_status(r->scheduler, r->fence);
    if (status == SI_NATIVE_FENCE_FAILED)
        r->fault = 1;
    if (status != SI_NATIVE_FENCE_COMPLETE)
        return 0;
    if (r->original_slot) {
        if (*r->original_slot != (uint32_t)(uintptr_t)r->original_wrapper ||
            native_pointer(r->original_wrapper, SI_REGISTRATION_PROXY_OFFSET)) {
            r->fault = 1;
            return 0;
        }
        /* A pre-retirement native proxyAlive may have queued this borrowed
         * empty wrapper before our fence. Clear only that exact old pointer. */
        if (*r->borrowed_slot == (uint32_t)(uintptr_t)r->original_wrapper)
            *r->borrowed_slot = 0;
        else if (*r->borrowed_slot) {
            r->fault = 1;
            return 0;
        }
    }
    r->phase = SI_REGISTRATION_CLOSED;
    return 1;
}
int si_child_registration_dispose(struct si_child_registration *r) {
    if (!on_si(r) || !si_child_registration_poll(r) || !si_callback_gate_child_drained(r->gate) ||
        !si_child_native_lifetime_dispose(&r->lifetime))
        return 0;
    if (r->private_reply && pthread_mutex_destroy(&r->reply.mutex)) {
        r->fault = 1;
        return 0;
    }
    r->phase = SI_REGISTRATION_DISPOSED;
    return 1;
}

int si_child_registration_restore_original(struct si_child_registration *r,
                                           const struct si_child_registration_api *typed,
                                           const void *factory, void *listener, void *reply) {
    if (!on_si(r) || r->private_reply || r->fault || r->phase != SI_REGISTRATION_DISPOSED ||
        !r->original_slot || !r->original_wrapper || !r->original_vtable || !typed ||
        !typed->construct || !typed->connect || !typed->release || !typed->proxy_vtable ||
        !typed->service_vtable || !factory || !listener || !reply ||
        !si_callback_gate_child_drained(r->gate)) {
        return 0;
    }
    if (*r->original_slot != (uint32_t)(uintptr_t)r->original_wrapper ||
        (*r->borrowed_slot && *r->borrowed_slot != *r->original_slot))
        goto fault;
    if (!r->restore_started) {
        if (native_pointer(r->original_wrapper, SI_REGISTRATION_PROXY_OFFSET) ||
            *(const uint32_t *)r->original_wrapper != r->original_vtable)
            goto fault;
        r->restore_started = 1;
        /* The retained original outer object has the same generated type and
         * no remaining tracked reference. Complete its D1, then recreate it
         * with the actual typed C1; its registry address never changes. */
        typed->release(r->original_wrapper);
        typed->construct(r->original_wrapper, CP_SMARTPHONE_SERVICE_INSTANCE, reply, factory,
                         listener);
    }
    void *proxy = native_pointer(r->original_wrapper, SI_REGISTRATION_PROXY_OFFSET);
    void *service = proxy ? native_pointer(proxy, SI_REGISTRATION_PROXY_REPLY_OFFSET +
                                                      SI_REGISTRATION_PROXY_OFFSET)
                          : NULL;
    if (!service || !carplay_service_instance(proxy) ||
        *(const uint32_t *)r->original_wrapper != r->original_vtable ||
        native_pointer(proxy, 0) != typed->proxy_vtable ||
        native_pointer(service, 0) != typed->service_vtable ||
        native_pointer(proxy, SI_REGISTRATION_PROXY_LISTENER_OFFSET) != listener ||
        native_pointer(service, SI_REGISTRATION_SERVICE_IMPL_OFFSET) != reply ||
        *r->original_slot != (uint32_t)(uintptr_t)r->original_wrapper ||
        (*r->borrowed_slot && *r->borrowed_slot != *r->original_slot))
        goto fault;
    if (!r->restore_connect_started) {
        r->restore_connect_started = 1;
        int result = typed->connect(r->original_wrapper);
        cp_log_printf("[si-child] COMM original reconnect result=%d\n", result);
        if (result != SI_REGISTRATION_CONNECT_OK) {
            goto fault;
        }
    }
    if (!r->restore_fence && !si_native_scheduler_fence(r->scheduler, &r->restore_fence))
        goto fault;
    enum si_native_fence_status status =
        si_native_scheduler_fence_status(r->scheduler, r->restore_fence);
    if (status == SI_NATIVE_FENCE_FAILED)
        goto fault;
    return status == SI_NATIVE_FENCE_COMPLETE;
fault:
    r->fault = 1;
    cp_log_puts("[si-child] original registration restore conflict; retaining ownership\n");
    return 0;
}

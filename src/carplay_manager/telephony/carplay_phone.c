#include "carplay_phone.h"
#include "phone_lists.h"
#include "../iap2/iap2_phone.h"
#include "../../common/carplay_bus_protocol.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
struct carplay_phone {
    struct cm_phone_lists lists;
    carplay_phone_publish_fn publish;
    void *context;
};
struct carplay_phone *carplay_phone_start(carplay_phone_publish_fn publish, void *context) {
    if (!publish) {
        return NULL;
    }
    struct carplay_phone *p = calloc(1, sizeof(*p));
    if (!p) {
        return NULL;
    }
    p->publish = publish;
    p->context = context;
    carplay_phone_reset(p);
    return p;
}
void carplay_phone_stop(struct carplay_phone *p) {
    free(p);
}
void carplay_phone_reset(struct carplay_phone *p) {
    if (!p) {
        return;
    }
    memset(&p->lists, 0, sizeof(p->lists));
    carplay_phone_update(p, &(struct iap2_phone_state){0});
    carplay_phone_receive_lists(p, NULL, 0);
}
size_t carplay_phone_command(const unsigned char *command, size_t n, unsigned char *out,
                             size_t cap) {
    if (n != CARPLAY_PHONE_COMMAND_BYTES) {
        return 0;
    }
    return cm_phone_command(command[0], command[1], out, cap);
}
void carplay_phone_update(struct carplay_phone *r, const struct iap2_phone_state *s) {
    if (!r || !s) {
        return;
    }
    const struct iap2_phone_communications *c = &s->communications;
    const struct iap2_phone_power *p = &s->power;
    char carrier[IAP2_PHONE_TEXT_BYTES], text[1024];
    memcpy(carrier, c->carrier, sizeof(carrier));
    carrier[sizeof(carrier) - 1] = 0;
    carrier[strcspn(carrier, "\r\n")] = 0;
    int n =
        snprintf(text, sizeof(text),
                 "signal:n:%d\nregistration:n:%d\nairplane:b:%d\ncarrier:s:%s\nbattery:n:%"
                 "d\ncharging:n:%d\n",
                 c->present & IAP2_PHONE_PRESENT(IAP2_COM_SIGNAL) ? (int)c->signal : -1,
                 c->present & IAP2_PHONE_PRESENT(IAP2_COM_REGISTRATION) ? (int)c->registration : -1,
                 !!c->airplane, carrier,
                 p->present & IAP2_PHONE_PRESENT(IAP2_POWER_LEVEL) ? (int)p->level : -1,
                 p->present & IAP2_PHONE_PRESENT(IAP2_POWER_CHARGING) ? (int)p->charging : -1);
    if (n > 0 && (size_t)n < sizeof(text)) {
        r->publish(r->context, CPHB_EVT_TEL_COMM, text, (size_t)n);
    }
}
void carplay_phone_receive_lists(struct carplay_phone *r, const unsigned char *p, size_t n) {
    if (!r || !cm_phone_lists_receive(&r->lists, p, n)) {
        return;
    }
    char *text = malloc(CM_PHONE_LIST_TEXT_BYTES);
    if (!text) {
        return;
    }
    size_t size = cm_phone_lists_text(&r->lists, text, CM_PHONE_LIST_TEXT_BYTES);
    if (size) {
        r->publish(r->context, CPHB_EVT_TEL_LISTS, text, size);
    }
    free(text);
}

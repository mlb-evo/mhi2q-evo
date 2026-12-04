/* Offline ABI fixture only; never link this into a runtime hook. Unicorn routes
 * exactly the two saved addUniqueID call boundaries through these adapters. */
#include "../src/hook_smartphone_integrator/canonical_identity.h"
static struct si_canonical_identity identity;
int si_oracle_resolve(const struct si_canonical_api *api, void *proxy,
                      struct si_native_payload *payload, uint32_t *id) {
    return si_canonical_init(&identity, api) &&
           si_canonical_resolve(&identity, proxy, payload,
                                payload->connection == SI_NATIVE_CONNECTION_WLAN, id);
}
void si_oracle_hash(void *proxy, unsigned vendor, unsigned product, const void *serial,
                    void *address) {
    si_canonical_hash(&identity, proxy, vendor, product, serial, address);
}
unsigned si_oracle_attached(void *proxy, uint32_t id) {
    return si_canonical_attached(&identity, proxy, id);
}

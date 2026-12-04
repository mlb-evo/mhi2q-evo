#ifndef SI_WIRELESS_PAYLOAD_H
#define SI_WIRELESS_PAYLOAD_H
#include "p5092_support.h"
#include "../common/carplay_bt_bootstrap.h"
/* Exact phone identity bytes from the authenticated BT bootstrap. */
struct si_wireless_identity {
    size_t serial_size, name_size;
    unsigned char serial[CP_BT_SERIAL_MAX_BYTES];
    char name[CP_BT_NAME_MAX_BYTES + 1];
};
/* Reviewed setString path 0x40398 in saved libutil copies the counted byte
 * representation for encoding 3. Encoding 2 appends Latin-1 code points and
 * must not be used for arbitrary serial/name bytes. No inferred enum name. */
enum { SI_NATIVE_WIRELESS_BYTES_ENCODING = 3, SI_NATIVE_WIRELESS_BYTES_COPY = 1 };
/* SI-thread caller owns the constructed payload until destroy. Readiness is
 * not implied by construction. Resolve canonical ID/address separately through
 * stock persisted addUniqueID, then explicit upsert. Outputs unchanged on
 * input/API validation failure; never memcpy a constructed payload. */
int si_wireless_payload_make(const struct si_p5092_support *api, struct si_native_payload *payload,
                             const struct si_wireless_identity *identity);
void si_wireless_payload_destroy(const struct si_p5092_support *api,
                                 struct si_native_payload *payload);
#endif

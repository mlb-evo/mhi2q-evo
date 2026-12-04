#ifndef SI_P5092_RECORDS_H
#define SI_P5092_RECORDS_H
#include "records.h"
/* QNX/ARM binding, invoked only by the SI-owned drain event. Validates the
 * executable singleton address and complete stock add/copy/remove code gates.
 * Host builds return false without dereferencing firmware addresses. */
/* Prepare before interception, even before the singleton is instantiated.
 * After installing the add detour, replace prepared.add with its original RX
 * trampoline. Keep the prepared API private to the verified runtime. */
int si_p5092_records_prepare(struct si_record_api *prepared);
/* Captures the SI event thread and current proxy only; the supplied API must
 * already have passed prepare. This does not recheck a now-intercepted body. */
int si_p5092_records_bind_prepared(struct si_record_store *store,
                                   const struct si_record_api *prepared);
int si_p5092_records_bind(struct si_record_store *store);
#endif

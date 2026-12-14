#ifndef P5092_ENTRY_ADAPTER_H
#define P5092_ENTRY_ADAPTER_H

#include "p5092_entry_lookup.h"

/* Saved P5092 ARM32 object ABI. Use only after the firmware fingerprint gate.
 * Calls must be serialized with lookup capture/query/cleanup. This adapter does
 * not install patches, validate arbitrary pointers, or load into a process. */
enum { FP_REQUEST_FQN = 5 };
const void *fp_p5092_active_fqn(const void *state, int client, uint64_t *id);

int fp_p5092_capture(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                     const void *wrapper, const void *descriptor);
int fp_p5092_query(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                   const void *state, int client);

#endif

#ifndef CP_EXIT_IDENTIFIER_H
#define CP_EXIT_IDENTIFIER_H
#include "exit_records.h"
#include "exit_rules.h"
#include <stddef.h>
/* Port of the P5092 libPathfinderApp single-maneuver ExitView identifier
 * construction (3FBC28): junction lane data -> records (3FAFB8) -> model
 * (A27928) -> general rules -> identifier, then reduced rules on the same
 * model -> identifier. Pure data. Differentially tested against native ARM
 * emulation (tools/firmware/emulate_p5092_exit_junction.py). */

/* Native returns of 3FBC28. */
enum { CP_EXIT_IDENTIFIER_NONE = 0, CP_EXIT_IDENTIFIER_BUILT = 1 };
/* Model header bit A25550 sets when the records came from lane connections. */
enum { CP_EXIT_HEADER_CONNECTED = 0x80 };
/* Identifier text bound for the single maneuver built here (no linked leg,
 * so no linked tokens): the header byte, then one separated record per
 * record slot and one section per additional lane, and the terminator. */
enum {
    CP_EXIT_ID_HEADER_CHARS = 2, /* CP_EXIT_ID_HEADER_FORMAT of one byte */
    CP_EXIT_IDENTIFIER_CAPACITY = CP_EXIT_ID_HEADER_CHARS +
                                  (CP_EXIT_MODEL_RECORD_CAPACITY + CP_EXIT_MODEL_EXTRA_CAPACITY) *
                                      (CP_EXIT_ID_RECORD_CHARS + 1) +
                                  1
};
typedef struct {
    char general[CP_EXIT_IDENTIFIER_CAPACITY], reduced[CP_EXIT_IDENTIFIER_CAPACITY];
} cp_exit_identifiers_t;

/* Returns CP_EXIT_IDENTIFIER_BUILT with both identifiers (each "" when the
 * rules leave the model invalid), CP_EXIT_IDENTIFIER_NONE when the junction
 * has no route direction or its model is invalid, or CP_EXIT_MODEL_UNSUPPORTED
 * for special-lane junctions (special[0] or special[1] set; native paths
 * 3FBEB4/3FBE24 are not ported) and CP_EXIT_MODEL_CAPACITY when the records
 * do not fit. */
int cp_exit_identifiers_build(const cp_exit_junction_t *, cp_exit_identifiers_t *);
#endif

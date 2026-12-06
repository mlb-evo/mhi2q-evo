#include "exit_identifier.h"

int cp_exit_identifiers_build(const cp_exit_junction_t *j, cp_exit_identifiers_t *out) {
    static cp_exit_model_t m;
    cp_exit_record_t records[CP_EXIT_RECORDS_CAPACITY];
    unsigned count;
    out->general[0] = out->reduced[0] = 0;
    if (!j->route) {
        return CP_EXIT_IDENTIFIER_NONE;
    }
    if (j->special[0] || j->special[1]) {
        return CP_EXIT_MODEL_UNSUPPORTED;
    }
    int built = cp_exit_records_build(j, 0, records, &count);
    if (built == CP_EXIT_MODEL_CAPACITY || count > CP_EXIT_MODEL_RECORD_CAPACITY) {
        return CP_EXIT_MODEL_CAPACITY;
    }
    /* A27928 with no side roads and no kind events. */
    cp_exit_model_init(&m);
    m.legs[0].header &=
        (uint8_t) ~(CP_EXIT_HEADER_BIT1 | CP_EXIT_HEADER_BIT2 | CP_EXIT_HEADER_KIND_EVENTS);
    for (unsigned i = 0; i < count; ++i) {
        int result = cp_exit_model_add(&m, &records[i]);
        if (result != CP_EXIT_MODEL_OK) {
            return result == CP_EXIT_MODEL_CAPACITY ? result : CP_EXIT_IDENTIFIER_NONE;
        }
    }
    if (cp_exit_model_finish(&m) != CP_EXIT_MODEL_OK) {
        return CP_EXIT_IDENTIFIER_NONE;
    }
    if (built == CP_EXIT_RECORDS_CONNECTED) { /* A25550 */
        m.legs[0].header |= CP_EXIT_HEADER_CONNECTED;
    } else {
        m.legs[0].header &= (uint8_t)~CP_EXIT_HEADER_CONNECTED;
    }
    cp_exit_rules_apply(&m, CP_EXIT_RULES_GENERAL);
    if (cp_exit_model_identifier(&m, out->general, sizeof(out->general)) < 0) {
        return CP_EXIT_MODEL_CAPACITY;
    }
    cp_exit_rules_apply(&m, CP_EXIT_RULES_REDUCED);
    if (cp_exit_model_identifier(&m, out->reduced, sizeof(out->reduced)) < 0) {
        return CP_EXIT_MODEL_CAPACITY;
    }
    return CP_EXIT_IDENTIFIER_BUILT;
}

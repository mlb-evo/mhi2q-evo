#ifndef CP_EXIT_RULES_H
#define CP_EXIT_RULES_H
#include "exit_model.h"
#include <stdint.h>
/* Port of the P5092 libPathfinderApp ExitView validity rules (A2A278 and
 * A2A1D0): the lane reduction applied to a decoded model before its
 * identifier is built. The rule values are the saved
 * navigation/resources/app/au/eu/exitview/validityrules.xml, embedded as
 * cp_exit_rules_table (checked against the XML by the fixture test). Pure
 * data: no map, phone or firmware state. Differentially tested against
 * native ARM emulation (tools/firmware/emulate_p5092_exit_rules.py). */

/* XML ruletype / maneuvertype / geometrytype codes (parser 0x2F6444). The
 * XML sets useCompleteLaneReduction false, so A266B8 never selects the
 * minimal rule type and the table omits it. */
enum { CP_EXIT_RULES_GENERAL = 0, CP_EXIT_RULES_REDUCED = 1 };
enum { CP_EXIT_RULES_MANEUVER_FIRST = 0, CP_EXIT_RULES_MANEUVER_LINKED = 1 };
enum { CP_EXIT_RULES_GEOMETRY_STANDARD = 0, CP_EXIT_RULES_GEOMETRY_BIFURCATION = 1 };
/* A26678: a leg whose directions are exactly these two is a bifurcation. */
enum { CP_EXIT_RULES_BIFURCATION_FIRST = 7, CP_EXIT_RULES_BIFURCATION_LAST = 9 };
/* Native leg result (+52) when the linked leg's entrance lanes do not match
 * the first leg's recommended exit lanes after the rules (A2A220). */
enum { CP_EXIT_RULES_LINK_MISMATCH = 11 };
enum {
    CP_EXIT_RULES_SET_COUNT = 8,
    CP_EXIT_RULES_COMBINATION_CAPACITY = 6,
    CP_EXIT_RULES_COMBINATION_SIZE = 2
};
/* Fork/merge limit slots, named as in the XML (Outer/Middle/Inner). */
enum {
    CP_EXIT_RULES_OUTER = 0,
    CP_EXIT_RULES_MIDDLE = 1,
    CP_EXIT_RULES_INNER = 2,
    CP_EXIT_RULES_SLOTS
};
/* Exit road (the recommended direction) or other road. */
enum { CP_EXIT_RULES_EXIT = 0, CP_EXIT_RULES_OTHER = 1, CP_EXIT_RULES_ROADS };

/* One ValidityRules object (vtable 0x1709020), field offsets in comments. */
typedef struct {
    uint8_t rule_type, maneuver, geometry;
    uint8_t lanes_exit_road, lanes_other_road, lanes_total, entrance_lanes;  /* +4..+16 */
    uint8_t fork[CP_EXIT_RULES_ROADS][CP_EXIT_RULES_SLOTS];                  /* +20..+40 */
    uint8_t merge[CP_EXIT_RULES_ROADS][CP_EXIT_RULES_SLOTS];                 /* +44..+64 */
    uint8_t middle_lane_split, link_allowed, side_road_main, side_road_exit; /* +68..+71 */
    uint8_t recommended_lanes, hov_lanes;                                    /* +72, +88 */
    unsigned combination_count;                                              /* vector +76 */
    uint8_t combinations[CP_EXIT_RULES_COMBINATION_CAPACITY][CP_EXIT_RULES_COMBINATION_SIZE];
} cp_exit_rules_t;

extern const cp_exit_rules_t cp_exit_rules_table[CP_EXIT_RULES_SET_COUNT];

/* Rule set for a key (map lookup 0x2F6224), or NULL. */
const cp_exit_rules_t *cp_exit_rules_find(unsigned rule_type, unsigned maneuver, unsigned geometry);
/* A2A278: applies rule_type to the legs of a model that cp_exit_model_finish
 * accepted. Leaves the model unchanged when its first leg has no records.
 * Returns the first leg's native result: CP_EXIT_MODEL_OK, or
 * CP_EXIT_RULES_LINK_MISMATCH (also stored in model->result). The rules edit
 * the legs only; prepared rows still describe the input. */
int cp_exit_rules_apply(cp_exit_model_t *, unsigned rule_type);
#endif

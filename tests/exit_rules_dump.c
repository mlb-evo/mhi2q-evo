/* Prints cp_exit_rules_apply output for "rule_type identifier" lines on
 * stdin, one JSON object per line, in the layout of
 * emulate_p5092_exit_rules.run. A line "table" prints cp_exit_rules_table. */
#include "../src/common/navigation/exit_rules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void records(const cp_exit_record_t *r, unsigned n) {
    putchar('[');
    for (unsigned i = 0; i < n; ++i) {
        printf("%s[%u,%u,%u,%u,%u,%u]", i ? "," : "", r[i].from, r[i].direction, r[i].to,
               r[i].forced, r[i].recommended, r[i].kind);
    }
    putchar(']');
}
static void numbers(const uint8_t *v, unsigned n) {
    for (unsigned i = 0; i < n; ++i) {
        printf(",%u", v[i]);
    }
}
static void table(void) {
    for (unsigned i = 0; i < CP_EXIT_RULES_SET_COUNT; ++i) {
        const cp_exit_rules_t *r = &cp_exit_rules_table[i];
        printf("{\"key\":[%u,%u,%u],\"numbers\":[%u,%u,%u,%u", r->rule_type, r->maneuver,
               r->geometry, r->lanes_exit_road, r->lanes_other_road, r->lanes_total,
               r->entrance_lanes);
        numbers(r->fork[CP_EXIT_RULES_EXIT], CP_EXIT_RULES_SLOTS);
        numbers(r->fork[CP_EXIT_RULES_OTHER], CP_EXIT_RULES_SLOTS);
        numbers(r->merge[CP_EXIT_RULES_EXIT], CP_EXIT_RULES_SLOTS);
        numbers(r->merge[CP_EXIT_RULES_OTHER], CP_EXIT_RULES_SLOTS);
        printf("],\"bools\":[%u,%u,%u,%u,%u,%u],\"combinations\":[", r->middle_lane_split,
               r->link_allowed, r->side_road_main, r->side_road_exit, r->recommended_lanes,
               r->hov_lanes);
        for (unsigned c = 0; c < r->combination_count; ++c) {
            printf("%s[%u,%u]", c ? "," : "", r->combinations[c][0], r->combinations[c][1]);
        }
        printf("]}\n");
    }
}
int main(void) {
    static cp_exit_model_t m;
    char line[1100];
    while (fgets(line, sizeof(line), stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strcmp(line, "table")) {
            table();
            continue;
        }
        unsigned types[4], count = 0;
        const char *p = line;
        char *end;
        do {
            if (count == 4) {
                return 1;
            }
            types[count++] = (unsigned)strtoul(p, &end, 10);
            if (end == p) {
                return 1;
            }
            p = end + 1;
        } while (*end == ',');
        if (*end != ' ') {
            return 1;
        }
        const char *identifier = end + 1;
        int decoded = cp_exit_model_parse(&m, identifier);
        printf("{\"identifier\":\"%s\",\"rule_types\":[", identifier);
        for (unsigned i = 0; i < count; ++i) {
            printf("%s%u", i ? "," : "", types[i]);
        }
        printf("],\"decoded\":%d", decoded);
        if (decoded != CP_EXIT_MODEL_OK) {
            printf("}\n");
            continue;
        }
        printf(",\"stages\":[");
        for (unsigned i = 0; i < count; ++i) {
            char encoded[1100];
            int result = cp_exit_rules_apply(&m, types[i]);
            if (cp_exit_model_identifier(&m, encoded, sizeof(encoded)) < 0) {
                return 1;
            }
            printf("%s{\"result\":%d,\"encoded\":\"%s\"}", i ? "," : "", result, encoded);
        }
        printf("],\"legs\":[");
        for (unsigned k = 0; k < m.leg_count; ++k) {
            const cp_exit_leg_t *leg = &m.legs[k];
            printf("%s{\"header\":%u,\"directions\":[", k ? "," : "", leg->header);
            for (unsigned d = 0; d < leg->direction_count; ++d) {
                printf("%s%u", d ? "," : "", leg->directions[d]);
            }
            printf("],\"recommended\":%d,\"route\":%d,\"records\":", leg->recommended, leg->route);
            records(leg->records, leg->record_count);
            printf(",\"extras\":");
            records(leg->extras, leg->extra_count);
            putchar('}');
        }
        printf("]}\n");
    }
    return 0;
}

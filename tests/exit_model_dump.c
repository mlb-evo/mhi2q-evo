/* Prints cp_exit_model_parse output for identifiers on stdin, one JSON object
 * per line, in the layout of emulate_p5092_exit_identifier.run(full=True). */
#include "../src/common/navigation/exit_model.h"
#include <stdio.h>
#include <string.h>

static void record(const cp_exit_record_t *r) {
    printf("[%u,%u,%u,%u,%u,%u]", r->from, r->direction, r->to, r->forced, r->recommended, r->kind);
}
static void records(const cp_exit_record_t *r, unsigned n) {
    putchar('[');
    for (unsigned i = 0; i < n; ++i) {
        if (i) {
            putchar(',');
        }
        record(&r[i]);
    }
    putchar(']');
}
static void rows(const cp_exit_row_t *r, unsigned n) {
    putchar('[');
    for (unsigned i = 0; i < n; ++i) {
        printf("%s[%d,%d,%.9g,%.9g,%u,%u,%u,%u]", i ? "," : "", r[i].first, r[i].last,
               (double)r[i].entrance, (double)r[i].outgoing, r[i].entrance_width,
               r[i].outgoing_width, r[i].fork_last, r[i].fork_first);
    }
    putchar(']');
}
int main(void) {
    static cp_exit_model_t m;
    char line[1100];
    while (fgets(line, sizeof(line), stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        int result = cp_exit_model_parse(&m, line);
        printf("{\"identifier\":\"%s\",\"result\":%d,\"legs\":[", line, result);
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
        printf("],\"prepared\":[");
        for (unsigned k = 0; k < CP_EXIT_MODEL_LEG_CAPACITY; ++k) {
            const cp_exit_prepared_t *p = &m.prepared[k];
            printf("%s{\"rows\":", k ? "," : "");
            rows(p->rows, p->row_count);
            printf(",\"extras\":");
            rows(p->extras, p->extra_count);
            printf(",\"events\":[");
            for (unsigned i = 0; i < p->event_count; ++i) {
                const cp_exit_event_t *e = &p->events[i];
                printf("%s[%.9g,%d,%d,%d,%d]", i ? "," : "", (double)e->position, e->first_stage,
                       e->last_stage, e->style, e->row);
            }
            printf("]}");
        }
        printf("]}\n");
    }
    return 0;
}

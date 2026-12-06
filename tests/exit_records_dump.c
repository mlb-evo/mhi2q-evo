/* Prints cp_exit_records_build output for junctions on stdin, one JSON object
 * per line, in the layout of emulate_p5092_exit_records.run. Input line:
 * override entrance directions route bias special0 special1 entrance_count
 * entrance_mask exit_count exit_mask outgoing[16] connection_count, then
 * type forced from direction to per connection. */
#include "../src/common/navigation/exit_records.h"
#include <stdio.h>

static int field(long *value) {
    return scanf("%ld", value) == 1;
}
static int read_junction(cp_exit_junction_t *j, long *override) {
    long v[11], n;
    for (unsigned i = 0; i < 11; ++i) {
        if (!field(&v[i])) {
            return 0;
        }
    }
    *override = v[0];
    j->entrance_lanes = (uint8_t)v[1];
    j->direction_mask = (uint16_t)v[2];
    j->route = (int8_t)v[3];
    j->split_bias = (uint8_t)v[4];
    j->special[0] = (uint8_t)v[5];
    j->special[1] = (uint8_t)v[6];
    j->special_entrance.count = (uint8_t)v[7];
    j->special_entrance.mask = (uint32_t)v[8];
    j->special_exit.count = (uint8_t)v[9];
    j->special_exit.mask = (uint32_t)v[10];
    for (unsigned d = 0; d < CP_EXIT_RECORDS_DIRECTION_SLOTS; ++d) {
        if (!field(&n)) {
            return 0;
        }
        j->outgoing_lanes[d] = (uint8_t)n;
    }
    if (!field(&n) || n < 0 || n > CP_EXIT_RECORDS_CONNECTION_CAPACITY) {
        return 0;
    }
    j->connection_count = (unsigned)n;
    for (unsigned i = 0; i < j->connection_count; ++i) {
        long c[5];
        for (unsigned k = 0; k < 5; ++k) {
            if (!field(&c[k])) {
                return 0;
            }
        }
        cp_exit_connection_t x = {(uint8_t)c[0], (uint8_t)c[1], (uint8_t)c[2], (uint8_t)c[3],
                                  (uint8_t)c[4]};
        j->connections[i] = x;
    }
    return 1;
}
int main(void) {
    cp_exit_junction_t j;
    cp_exit_record_t records[CP_EXIT_RECORDS_CAPACITY];
    long override;
    while (read_junction(&j, &override)) {
        unsigned count;
        int result = cp_exit_records_build(&j, (int) override, records, &count);
        printf("{\"result\":%d,\"records\":[", result);
        for (unsigned i = 0; i < count; ++i) {
            const cp_exit_record_t *r = &records[i];
            printf("%s[%u,%u,%u,%u,%u,%u]", i ? "," : "", r->from, r->direction, r->to, r->forced,
                   r->recommended, r->kind);
        }
        printf("]}\n");
    }
    return 0;
}

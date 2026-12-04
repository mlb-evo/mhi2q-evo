#include "../src/maneuver_render/distance_guidance.h"
#include <assert.h>
#include <string.h>
int main(void) {
    /* Independent literal: 75 metres remaining, 200 metre approach span. */
    const unsigned char wire[48] = {0x06, 0x60, 6, 1, 1, 0, 0, 0, 75, 0, 0, 0, 200};
    cr_cmd_t cmd, complete, man = {0};
    cr_distance_snapshot_t snapshot = {0};
    memcpy(&cmd, wire, sizeof(cmd));
    cr_distance_t d = cr_distance_decode(&cmd);
    assert(sizeof(cmd) == 48 && d.remaining_m == 75 && d.span_m == 200);
    route_path_t path = {0};
    path.seg_count = 2;
    path.segs[0] = (route_seg_t){.type = RSEG_LINE, .x0 = 0, .y0 = -1.5f, .x1 = 0, .y1 = -1};
    path.segs[1] = (route_seg_t){.type = RSEG_LINE, .x0 = 0, .y0 = -1, .x1 = 0, .y1 = 1};
    assert(fabsf(cr_distance_cut(&path, d, .1f) - .9375f) < 1e-6f);
    path.junction_x = 10;
    path.junction_y = -20;
    for (int i = 0; i < 2; ++i) {
        path.segs[i].x0 += 10;
        path.segs[i].x1 += 10;
        path.segs[i].y0 -= 20;
        path.segs[i].y1 -= 20;
    }
    assert(fabsf(cr_distance_cut(&path, d, .1f) - .9375f) < 1e-6f);
    d.remaining_m = 0;
    assert(cr_distance_cut(&path, d, .1f) == 1.5f);
    d.remaining_m = 200;
    assert(cr_distance_cut(&path, d, .1f) == 0);
    d.remaining_m = 201;
    assert(cr_distance_cut(&path, d, .1f) == 0);
    assert(cr_distance_cut(&path, cr_distance_unknown(), .1f) == 0);
    d.remaining_m = 75;
    d.span_m = 0;
    assert(cr_distance_cut(&path, d, .1f) == 0);
    cmd.flags = 0;
    assert(cr_distance_decode(&cmd).remaining_m == CR_DISTANCE_UNKNOWN);
    man.cmd = CMD_MANEUVER;
    man.flags = CR_DISTANCE_FLAG;
    man.payload[0] = 2;
    assert(!cr_distance_snapshot_feed(&snapshot, &man, &complete) && snapshot.waiting);
    /* An arbitrary number of frames may pass before the second TCP record. */
    assert(snapshot.waiting);
    cmd.flags = CR_DISTANCE_FLAG;
    assert(cr_distance_snapshot_feed(&snapshot, &cmd, &complete) && !snapshot.waiting);
    assert(complete.payload[0] == 2);
    assert(!cr_distance_snapshot_feed(&snapshot, &man, &complete));
    cr_cmd_t clear = {0};
    clear.cmd = CMD_CLEAR;
    assert(!cr_distance_snapshot_feed(&snapshot, &clear, &complete) && !snapshot.waiting);
    assert(!cr_distance_snapshot_feed(&snapshot, &cmd, &complete));
    assert(!cr_distance_snapshot_feed(&snapshot, &man, &complete));
    man.payload[0] = 3;
    assert(!cr_distance_snapshot_feed(&snapshot, &man, &complete));
    assert(cr_distance_snapshot_feed(&snapshot, &cmd, &complete) && complete.payload[0] == 3);
    assert(!cr_distance_snapshot_feed(&snapshot, &man, &complete));
    cmd.flags = 0;
    assert(!cr_distance_snapshot_feed(&snapshot, &cmd, &complete) && !snapshot.waiting);
    return 0;
}

#include "../src/common/navigation/scene_decision.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static cp_scene_decision_t scene, decoded;
static cp_scene_decoder_t transaction;
static unsigned char wire[CP_SCENE_MAX_BYTES], out[CP_SCENE_MAX_BYTES];
static void word(unsigned char *p, unsigned v) {
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}
int main(int argc, char **argv) {
    FILE *f = fopen("tests/fixtures/guidance-scene.hex", "r");
    assert(f);
    size_t n = 0;
    unsigned v;
    while (fscanf(f, "%2x", &v) == 1) {
        assert(n < sizeof(wire));
        wire[n++] = (unsigned char)v;
    }
    fclose(f);
    assert(cp_scene_decode(wire, n, &scene));
    assert(scene.route == 1 && scene.maneuver == 2 && scene.map.key == 3 &&
           scene.view == CP_VIEW_KDK);
    assert(scene.map.count == 3 && scene.map.node_id == 42 && scene.map.entrance == 0 &&
           scene.map.exit == 1);
    assert(scene.map.roads[1].axis.points[1].x == -10);
    assert(scene.lanes.count == 2 && scene.lanes.event_index == 7 && scene.lanes.showing &&
           scene.lanes.complete);
    assert(scene.lanes.lanes[0].primary == -90 && scene.lanes.lanes[0].angles[1] == 0 &&
           scene.lanes.lanes[1].status == 2);
    assert(cp_scene_encode(&scene, out, sizeof(out)) == n && !memcmp(wire, out, n));
    for (size_t i = 0; i < n; ++i) {
        assert(!cp_scene_decode(wire, i, &decoded));
    }
    const unsigned offsets[] = {4,  36,  56,  60,  64,  84,  88,  132, 956, 964, 980,
                                32, 136, 140, 144, 152, 156, 796, 800, 804, 808, 820};
    const unsigned values[] = {4,          128, 21, 3, 0, 361, 11,    10,  7,     129, 0x7fc00000,
                               0xffffffff, 9,   2,  2, 2, 1,   65536, 256, 32768, 17,  1};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
        memcpy(out, wire, n);
        word(out + offsets[i], values[i]);
        assert(!cp_scene_decode(out, n, &decoded));
    }
    FILE *exit_fixture = fopen("tests/fixtures/guidance-straight-exit.hex", "r");
    assert(exit_fixture);
    size_t exit_n = 0;
    while (fscanf(exit_fixture, "%2x", &v) == 1) {
        out[exit_n++] = (unsigned char)v;
    }
    fclose(exit_fixture);
    assert(cp_scene_decode(out, exit_n, &decoded));
    assert(decoded.view == CP_VIEW_EXIT && decoded.exit_recommended == 2 &&
           decoded.exit_direction == 8 && !decoded.map.key);
    /* Identifier fields: general at 308, reduced at 552, 244 bytes each. */
    assert(!strcmp(decoded.exit_identifiers.general, "80-0803-1811") &&
           !strcmp(decoded.exit_identifiers.reduced, "80-0801-1811"));
    {
        unsigned char copy[CP_SCENE_MAX_BYTES];
        const unsigned at[] = {308, 552, 308 + 13, 552 + 243, 308 + 3};
        const unsigned char bad[] = {'8' + 0x20, 'g', 'A', 'A', 'a'};
        for (unsigned j = 0; j < sizeof(at) / sizeof(at[0]); ++j) {
            memcpy(copy, out, exit_n);
            copy[at[j]] = bad[j];
            assert(!cp_scene_decode(copy, exit_n, &decoded));
        }
        memcpy(copy, out, exit_n);
        memset(copy + 308, 'A', 244); /* no terminator */
        assert(!cp_scene_decode(copy, exit_n, &decoded));
        memcpy(copy, out, exit_n);
        memset(copy + 552, 0, 244); /* an empty reduced identifier is valid */
        assert(cp_scene_decode(copy, exit_n, &decoded) && !decoded.exit_identifiers.reduced[0]);
        memcpy(copy, out, exit_n);
        memcpy(copy + 308 + 12, "+0A01", 5); /* additional-lane section */
        assert(cp_scene_decode(copy, exit_n, &decoded) &&
               !strcmp(decoded.exit_identifiers.general, "80-0803-1811+0A01"));
        memcpy(copy, wire, n); /* identifiers only accompany the exit view */
        copy[308] = '8';
        assert(!cp_scene_decode(copy, n, &decoded));
    }
    assert(cp_scene_decode(out, exit_n, &decoded));
    word(out + 160, 0);
    assert(!cp_scene_decode(out, exit_n, &decoded));
    word(out + 160, 16);
    assert(!cp_scene_decode(out, exit_n, &decoded));
    word(out + 160, 7);
    word(out + 164, 7);
    word(out + 168, 7);
    assert(cp_scene_decode(out, exit_n, &decoded) && decoded.exit_direction == 7);
    assert(cp_scene_encode(&decoded, wire + n, sizeof(wire) - n) == exit_n);
    assert(!memcmp(wire + n, out, exit_n));
    word(out + 160, 8);
    word(out + 164, 8);
    word(out + 168, 8);
    word(out + 156, 4);
    assert(!cp_scene_decode(out, exit_n, &decoded));
    word(out + 156, 0);
    assert(!cp_scene_decode(out, exit_n, &decoded));
    const char *additional[] = {
        "tests/fixtures/guidance-mixed-exit.hex", "tests/fixtures/guidance-turn-continuation.hex",
        "tests/fixtures/guidance-shared-left.hex", "tests/fixtures/guidance-shared-right.hex"};
    for (unsigned fixture = 0; fixture < 4; ++fixture) {
        FILE *input = fopen(additional[fixture], "r");
        assert(input);
        size_t bytes = 0;
        while (fscanf(input, "%2x", &v) == 1) {
            out[bytes++] = (unsigned char)v;
        }
        fclose(input);
        assert(cp_scene_decode(out, bytes, &decoded));
        assert(decoded.diagram.valid && decoded.diagram.count == 1 &&
               decoded.diagram.sides[0] == 0);
        assert(decoded.diagram.exit_angle == (fixture == 1 ? -90 : fixture == 3 ? 45 : -45));
        if (!fixture) {
            assert(decoded.view == CP_VIEW_EXIT && decoded.exit_directions[0] == 6 &&
                   decoded.exit_directions[1] == 8);
        }
        if (fixture >= 2) {
            unsigned lane = fixture == 2 ? 0 : 1;
            assert(decoded.exit_directions[lane] == 8 &&
                   decoded.exit_secondary[lane] == (fixture == 2 ? 6 : 10));
            assert(decoded.lanes.lanes[lane].primary == 0 &&
                   decoded.lanes.lanes[lane].angle_count == 2);
        }
        assert(cp_scene_encode(&decoded, wire + n, sizeof(wire) - n) == bytes);
        assert(!memcmp(wire + n, out, bytes));
        const unsigned invalid_offsets[] = {200, 208, 272, 92, 164, 800};
        const unsigned invalid_values[] = {19, 180, 90, 90, 16, 255};
        for (unsigned j = 0; j < sizeof(invalid_offsets) / sizeof(invalid_offsets[0]); ++j) {
            if (fixture == 1 && (invalid_offsets[j] == 800)) {
                continue; /* KDK preserves raw unavailable roles. */
            }
            unsigned char copy[CP_SCENE_MAX_BYTES];
            memcpy(copy, out, bytes);
            word(copy + invalid_offsets[j], invalid_values[j]);
            assert(!cp_scene_decode(copy, bytes, &decoded));
        }
        if (fixture >= 2) {
            unsigned lane = fixture == 2 ? 0 : 1;
            const unsigned bad_secondary[] = {0, 8, 16};
            for (unsigned j = 0; j < 3; ++j) {
                unsigned char copy[CP_SCENE_MAX_BYTES];
                memcpy(copy, out, bytes);
                word(copy + 276 + lane * 4, bad_secondary[j]);
                assert(!cp_scene_decode(copy, bytes, &decoded));
            }
        }
        word(out + 84, 0); /* HUD must describe the manager's same selected road. */
        assert(!cp_scene_decode(out, bytes, &decoded));
    }
    cr_cmd_t c = {0};
    c.cmd = CMD_SCENE_BEGIN;
    word(c.payload, 1);
    word(c.payload + 4, (unsigned)n);
    assert(!cp_scene_receive(&transaction, &c));
    for (size_t at = 0; at < n; at += CP_SCENE_CHUNK_BYTES) {
        memset(&c, 0, sizeof(c));
        c.cmd = CMD_SCENE_DATA;
        word(c.payload, 1);
        word(c.payload + 4, (unsigned)at);
        size_t bytes = n - at < CP_SCENE_CHUNK_BYTES ? n - at : CP_SCENE_CHUNK_BYTES;
        memcpy(c.payload + 8, wire + at, bytes);
        assert(!cp_scene_receive(&transaction, &c));
        assert(!transaction.ready);
    }
    memset(&c, 0, sizeof(c));
    c.cmd = CMD_SCENE_COMMIT;
    word(c.payload, 1);
    assert(cp_scene_receive(&transaction, &c) && transaction.current.map.key == 3);
    c.cmd = CMD_SCENE_BEGIN;
    word(c.payload, 2);
    word(c.payload + 4, (unsigned)n);
    cp_scene_receive(&transaction, &c);
    c.cmd = CMD_SCENE_COMMIT;
    assert(!cp_scene_receive(&transaction, &c));
    assert(transaction.current.map.key == 3); /* No partial transaction is visible. */
    c.cmd = CMD_SCENE_DATA;
    word(c.payload, 2);
    word(c.payload + 4, CP_SCENE_MAX_BYTES);
    assert(!cp_scene_receive(&transaction, &c));
    if (argc > 1) {
        memset(&transaction, 0, sizeof(transaction));
        FILE *packets = fopen(argv[1], "rb");
        assert(packets);
        unsigned commits = 0;
        while (fread(&c, 1, sizeof(c), packets) == sizeof(c)) {
            commits += cp_scene_receive(&transaction, &c);
        }
        assert(feof(packets));
        fclose(packets);
        assert(commits == 1 && transaction.current.map.key == 3 &&
               transaction.current.map.roads[1].axis.points[1].x == -10);
    }
    puts("Manager scene: independent wire vector, atomic chunk transport and malformed inputs "
         "passed");
    return 0;
}

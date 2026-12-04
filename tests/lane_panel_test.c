/* Public lane layout and drawing receivers; no GPU or head-unit connection. */
#include "../src/maneuver_render/lane_panel.h"
#include "../src/maneuver_render/render.h"
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

static uint64_t geometry_hash = UINT64_C(14695981039346656037);
static unsigned vertices, cutouts, overlays;
static void hash_bytes(const void *data, size_t size) {
    const unsigned char *bytes = data;
    for (size_t i = 0; i < size; ++i) {
        geometry_hash ^= bytes[i];
        geometry_hash *= UINT64_C(1099511628211);
    }
}
void render_begin_overlay(cr_rect_t clip) {
    assert(clip.w > 0 && clip.h > 0);
    ++overlays;
}
void render_end_overlay(void) {}
void render_overlay_cutout(cr_rect_t area, float x, float y, float alpha) {
    assert(area.x == 0 && area.w == CR_DEFAULT_WIDTH);
    assert(area.y + area.h == CR_DEFAULT_HEIGHT);
    assert(x == CR_LANE_PANEL_FADE_X && y == CR_LANE_PANEL_FADE_Y);
    assert(alpha >= 0 && alpha <= 1);
    ++cutouts;
}
void render_overlay_mesh(const float *xy, int count, float x, float y, float r, float g, float b,
                         float alpha) {
    assert(count >= 0 && count % 3 == 0 && alpha > 0 && alpha <= 1);
    assert(isfinite(x) && isfinite(y) && r >= 0 && g >= 0 && b >= 0);
    for (int i = 0; i < count * 2; ++i) {
        assert(isfinite(xy[i]));
    }
    vertices += (unsigned)count;
    hash_bytes(xy, (size_t)count * 2 * sizeof(float));
    hash_bytes(&alpha, sizeof(alpha));
}
const cr_scene_info_t *cr_scene_info(const cr_scene_t *s) {
    (void)s;
    return NULL;
}
int cr_scene_project_bounds(const cr_scene_t *s, const float *m, float *b, float *exit) {
    (void)s;
    (void)m;
    (void)b;
    (void)exit;
    return 0;
}
void render_build_framing_matrix(float out[16], float aspect, float dolly) {
    (void)out;
    (void)aspect;
    (void)dolly;
}
int main(void) {
    cr_lane_guidance_t lanes = {0};
    cr_lane_panel_layout_t layout;
    cr_lane_panel_t *panel = cr_lane_panel_create();
    const cr_rect_t visible = {59, 27, 210, 153};
    assert(panel);
    lanes.showing = 1;
    lanes.count = 1;
    lanes.lanes[0].primary = 1000;
    cr_lane_panel_layout(&layout, &lanes, 210);
    assert(!layout.count); /* Entirely unknown guidance stays hidden. */
    lanes.count = 3;
    for (unsigned i = 0; i < 3; ++i) {
        lanes.lanes[i].primary = (int16_t)((int)i * 45 - 45);
        lanes.lanes[i].position = (uint16_t)(2 - i);
    }
    cr_lane_panel_layout(&layout, &lanes, 210);
    assert(layout.count == 3 && layout.cells[0].source == 2 && layout.cells[2].source == 0);
    lanes.lanes[1].position = lanes.lanes[0].position;
    cr_lane_panel_layout(&layout, &lanes, 210);
    assert(layout.cells[0].source == 0 && layout.cells[2].source == 2);
    lanes.count = 8;
    for (unsigned i = 0; i < 8; ++i) {
        lanes.lanes[i].position = (uint16_t)i;
        lanes.lanes[i].primary = 0;
        lanes.lanes[i].status = 0;
    }
    lanes.lanes[7].status = 2;
    cr_lane_panel_layout(&layout, &lanes, 210);
    assert(layout.count == 5 && layout.first == 3 && layout.cells[0].overflow == -1);
    assert(layout.cells[4].source == 7 && layout.cells[4].recommended);
    lanes.lanes[7].status = 0;
    lanes.lanes[0].status = 2;
    cr_lane_panel_layout(&layout, &lanes, 210);
    assert(layout.first == 0 && layout.cells[4].overflow == 1);
    /* All directions, joined glyphs, duplicate angles, neutral cells, overflow,
     * narrow/full widths and interrupted crossfades exercise emitted geometry. */
    double now = 1;
    for (int direction = -180; direction <= 180; direction += 45) {
        for (unsigned count = 1; count <= 8; ++count) {
            lanes.count = (uint8_t)count;
            for (unsigned i = 0; i < count; ++i) {
                lanes.lanes[i].position = (uint16_t)i;
                lanes.lanes[i].status = i % 2 ? 0 : 2;
                lanes.lanes[i].primary = i % 3 ? (int16_t)direction : -1000;
                lanes.lanes[i].angle_count = 3;
                lanes.lanes[i].angles[0] = (int16_t)direction;
                lanes.lanes[i].angles[1] = 0;
                lanes.lanes[i].angles[2] = (int16_t)direction;
            }
            for (unsigned width = 0; width < 2; ++width) {
                float w = width ? 328 : 210;
                assert(cr_lane_panel_update(panel, &lanes, w, now));
                assert(!cr_lane_panel_update(panel, &lanes, w, now));
                assert(cr_lane_panel_animating(panel, now));
                cr_lane_panel_draw(panel, visible, now + .125);
                cr_lane_panel_draw(panel, visible, now + .25);
                assert(!cr_lane_panel_animating(panel, now + .25));
                now += .1;
            }
        }
    }
    assert(vertices > 10000 && cutouts == 288 && overlays == 576);
    cr_lane_panel_clear(panel);
    assert(!cr_lane_panel_animating(panel, now));
    cr_lane_panel_draw(panel, visible, now);
    assert(cutouts == 288);
    cr_lane_panel_destroy(panel);
    printf("lane geometry: %u vertices, hash %016llx\n", vertices,
           (unsigned long long)geometry_hash);
    return 0;
}

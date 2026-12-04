#ifndef VP_GEOMETRY_H
#define VP_GEOMETRY_H

#define VP_WIDTH 1440
#define VP_HEIGHT 455

/* Calibration coordinates: pixels in the source buffer, top-left origin.
 * These rectangles annotate pixels only; they do not configure CarPlay or DM. */
typedef struct {
    int x, y, w, h;
} probe_rect;
typedef struct {
    probe_rect view, safe;
    int enabled, has_safe;
} probe_geometry;

/* Fixed source buffer; only the candidate safe rectangle changes with View. */
void probe_geometry_profile(probe_geometry *geometry, int mode);

#endif

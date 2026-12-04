#ifndef CR_STOCK_KDK_ARROW_H
#define CR_STOCK_KDK_ARROW_H
#include "stock_kdk_geometry.h"
#ifdef __cplusplus
extern "C" {
#endif
enum {
    CR_STOCK_KDK_ARROW_POINTS = 2 * CR_STOCK_KDK_MAX_POINTS + 3,
    CR_STOCK_KDK_ARROW_VERTICES = 6 * CR_STOCK_KDK_MAX_POINTS + 42,
    CR_STOCK_KDK_ARROW_TRIANGLES = 12 * CR_STOCK_KDK_MAX_POINTS + 96
};
typedef struct {
    const char *failure;
    cr_stock_kdk_path_t body;
    cr_stock_kdk_point_t tip;
    size_t top_count;
    cr_stock_kdk_point_t top[CR_STOCK_KDK_ARROW_POINTS];
    cr_stock_kdk_point_t outline[CR_STOCK_KDK_ARROW_POINTS];
    float body_distances[CR_STOCK_KDK_MAX_POINTS];
    size_t vertex_count, index_count;
    cr_stock_kdk_point_t vertices[CR_STOCK_KDK_ARROW_VERTICES];
    cr_stock_kdk_point_t normals[CR_STOCK_KDK_ARROW_VERTICES];
    float distances[CR_STOCK_KDK_ARROW_VERTICES];
    unsigned char head_vertex[CR_STOCK_KDK_ARROW_VERTICES];
    unsigned short indices[3 * CR_STOCK_KDK_ARROW_TRIANGLES];
    uint32_t color;
} cr_stock_kdk_arrow_t;
/* Flat zero-level selected route, with enough straight exit for the whole head.
 * Computes the route axis, head reservation and original 3D profile: upper face,
 * walls, bevel and rear closure. The native mesh has an open lower face.
 * Local shaft turns must not exceed 90 degrees; overlapping contours fail.
 * No guessed smoothing radius, progress/elevation model or stock process use.
 * Failure clears output; no live scene selection is performed here. */
int cr_stock_kdk_arrow_build(const cr_stock_kdk_t *doc, const cr_stock_kdk_road_t *roads,
                             size_t count, size_t entrance, size_t exit, cr_stock_kdk_arrow_t *out);
/* Sweep the recovered 3D profile over a supplied planar body centerline.
 * Head starts at the last body sample and extends by XML ArrowHeadLength.
 * Intentional global overlaps (chained routes) are allowed; local turns retain
 * the <=90 degree native miter constraint. No smoothing or old extrusion. */
int cr_stock_kdk_arrow_from_body(const cr_stock_kdk_t *doc, const cr_stock_kdk_path_t *body,
                                 cr_stock_kdk_arrow_t *out);
/* Same open-bottom beveled shaft section, with closed cut ends and no head.
 * Used for animation windows that do not contain an arrow tip. */
int cr_stock_kdk_shaft_from_body(const cr_stock_kdk_t *doc, const cr_stock_kdk_path_t *body,
                                 cr_stock_kdk_arrow_t *out);
#ifdef __cplusplus
}
#endif
#endif

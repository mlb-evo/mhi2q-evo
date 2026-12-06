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
/* OEM effective width / XML ArrowLineWidth, including selected-road width and
 * CameraScale/current camera scale. Nonpositive min/max disable their native
 * branches. All supplied widths/scales must otherwise be finite and positive.
 * Returns zero for invalid/missing configuration; does not infer a road class. */
float cr_stock_kdk_arrow_scale(const cr_stock_kdk_t *doc, float minimum_road_width,
                               float camera_scale);
/* Flat zero-level selected route, with enough straight exit for the whole head.
 * Computes the route axis, head reservation and original 3D profile: upper face,
 * walls, bevel and rear closure. The native mesh has an open lower face.
 * Obtuse corners are sampled as tangent-continuous quadratic bends using the
 * XML shaft/bevel width as cut distance, when adjacent segments have room.
 * Local miters still require <=90 degrees; overlapping contours fail.
 * No progress/elevation model or stock process use.
 * Scale multiplies all five XML dimensions before head/corner preparation.
 * Failure clears output; no live scene selection is performed here. */
int cr_stock_kdk_arrow_build(const cr_stock_kdk_t *doc, float scale,
                             const cr_stock_kdk_road_t *roads, size_t count, size_t entrance,
                             size_t exit, cr_stock_kdk_arrow_t *out);
/* Sweep the recovered 3D profile over a supplied planar body centerline.
 * Head starts at the last body sample and extends by scaled XML ArrowHeadLength.
 * Intentional global overlaps (chained routes) are allowed; local turns retain
 * the <=90 degree native miter constraint. No smoothing or old extrusion. */
int cr_stock_kdk_arrow_from_body(const cr_stock_kdk_t *doc, float scale,
                                 const cr_stock_kdk_path_t *body, cr_stock_kdk_arrow_t *out);
/* Shared OEM ArrowMesh input after a mode-specific binder has resolved the
 * planar body/tip and dimensions. ExitView derives head length from a clipped
 * terminal curve; KDK derives it from its profile. Height is not a base offset. */
int cr_stock_arrow_from_parameters(const cr_stock_kdk_path_t *body, const cr_stock_kdk_point_t *tip,
                                   float width, float head_width, float height, float bevel,
                                   uint32_t color, cr_stock_kdk_arrow_t *out);
/* ArrowMesh input without the 3D flag (EAA070): the beveled shaft along the
 * body, open at its front end and below, with the rear closure of the 3D
 * arrow. The body is cleaned as native (EAB37C, EB3AC8); `tip` is the unset
 * head position ExitView passes, which only sets the first lower right normal
 * (EA8C50) with the body at `height`. */
int cr_stock_arrow_shaft_from_parameters(const cr_stock_kdk_path_t *body,
                                         const cr_stock_kdk_point_t *tip, float width, float height,
                                         float bevel, uint32_t color, cr_stock_kdk_arrow_t *out);
/* Same open-bottom beveled shaft section, with closed cut ends and no head.
 * Used for animation windows that do not contain an arrow tip. */
int cr_stock_kdk_shaft_from_body(const cr_stock_kdk_t *doc, float scale,
                                 const cr_stock_kdk_path_t *body, cr_stock_kdk_arrow_t *out);
#ifdef __cplusplus
}
#endif
#endif

#ifndef CP_ROAD_AXIS_H
#define CP_ROAD_AXIS_H
#include <stddef.h>
#include <stdint.h>
enum {
    CR_STOCK_KDK_ROAD_CLASSES = 7,
    CR_STOCK_KDK_MAX_ROADS = 20,
    CR_STOCK_KDK_MAX_POINTS = 128,
    CR_STOCK_KDK_MAX_TRIANGLES = 280,
    CR_STOCK_KDK_SIDE_COUNT = 4
};
typedef struct {
    float x, y, z;
} cr_stock_kdk_point_t;
typedef struct {
    size_t count;
    cr_stock_kdk_point_t points[CR_STOCK_KDK_MAX_POINTS];
} cr_stock_kdk_path_t;
typedef struct {
    cr_stock_kdk_point_t p[3];
    uint32_t color;
} cr_stock_kdk_triangle_t;
typedef struct {
    size_t count;
    cr_stock_kdk_triangle_t triangles[CR_STOCK_KDK_MAX_TRIANGLES];
} cr_stock_kdk_mesh_t;
typedef enum {
    CR_STOCK_KDK_INNER_LEFT,
    CR_STOCK_KDK_INNER_RIGHT,
    CR_STOCK_KDK_OUTER_LEFT,
    CR_STOCK_KDK_OUTER_RIGHT
} cr_stock_kdk_side_t;
typedef struct {
    cr_stock_kdk_path_t axis;
    unsigned road_class, lane_count;
} cr_stock_kdk_road_t;
#endif

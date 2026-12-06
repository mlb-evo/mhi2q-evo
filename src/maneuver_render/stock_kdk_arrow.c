#include "stock_kdk_arrow.h"
#include <math.h>
#include <float.h>
#include <string.h>
static const float arrow_epsilon = 1e-5f;
enum { ARROW_CORNER_SAMPLES = 8 };
/* Split an obtuse route-axis corner into tangent-continuous small bends.
 * Cut distance is the full arrow width including bevel, in XML world units. */
static int smooth_obtuse(cr_stock_kdk_path_t *body, float cut) {
    cr_stock_kdk_path_t source = *body;
    body->count = 0;
    body->points[body->count++] = source.points[0];
    for (size_t i = 1; i + 1 < source.count; ++i) {
        cr_stock_kdk_point_t a = source.points[i - 1], b = source.points[i],
                             c = source.points[i + 1];
        float ax = b.x - a.x, ay = b.y - a.y, bx = c.x - b.x, by = c.y - b.y;
        if (ax * bx + ay * by >= -arrow_epsilon) {
            if (body->count == CR_STOCK_KDK_MAX_POINTS) {
                return 0;
            }
            body->points[body->count++] = b;
            continue;
        }
        float before = hypotf(ax, ay), after = hypotf(bx, by);
        if (cut * 2 >= before || cut * 2 >= after ||
            body->count + ARROW_CORNER_SAMPLES + 2 > CR_STOCK_KDK_MAX_POINTS) {
            return 0;
        }
        cr_stock_kdk_point_t start = {b.x - cut * ax / before, b.y - cut * ay / before, b.z};
        cr_stock_kdk_point_t end = {b.x + cut * bx / after, b.y + cut * by / after, b.z};
        for (unsigned step = 0; step <= ARROW_CORNER_SAMPLES; ++step) {
            float t = (float)step / ARROW_CORNER_SAMPLES, u = 1 - t;
            body->points[body->count++] =
                (cr_stock_kdk_point_t){u * u * start.x + 2 * u * t * b.x + t * t * end.x,
                                       u * u * start.y + 2 * u * t * b.y + t * t * end.y, b.z};
        }
    }
    if (body->count == CR_STOCK_KDK_MAX_POINTS) {
        return 0;
    }
    body->points[body->count++] = source.points[source.count - 1];
    return 1;
}
static int size_number(const cr_stock_kdk_t *doc, const char *name, float *value) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    if (!e || e->type != CR_STOCK_SIZE || e->count != 1 || !isfinite(e->numbers[0])) {
        return 0;
    }
    *value = e->numbers[0];
    return 1;
}
static int scaled_size(const cr_stock_kdk_t *doc, const char *name, float scale, float *value) {
    if (!isfinite(scale) || scale <= 0 || !size_number(doc, name, value) || *value <= 0) {
        return 0;
    }
    *value *= scale;
    return isfinite(*value) && *value > 0;
}
float cr_stock_kdk_arrow_scale(const cr_stock_kdk_t *doc, float minimum_road_width,
                               float camera_scale) {
    const cr_stock_kdk_entry_t *camera = cr_stock_kdk_find(doc, "CameraScale");
    float raw, minimum, maximum;
    if (!isfinite(minimum_road_width) || minimum_road_width <= 0 || !isfinite(camera_scale) ||
        camera_scale <= 0 || !camera || camera->type != CR_STOCK_FLOAT || camera->count != 1 ||
        !isfinite(camera->numbers[0]) || camera->numbers[0] <= 0 ||
        !size_number(doc, "ArrowLineWidth", &raw) || raw <= 0 ||
        !size_number(doc, "MinArrowLineWidth", &minimum) ||
        !size_number(doc, "MaxArrowLineWidth", &maximum)) {
        return 0;
    }
    /* OEM 0xaaa0fc: road-width cap precedes camera compensation. A nonpositive
     * minimum disables the complete compensation branch, not just its clamp. */
    float width = raw;
    if (maximum > 0) {
        width = fminf(fmaxf(width, minimum_road_width), maximum);
    }
    if (minimum > 0) {
        float ratio = camera->numbers[0] / camera_scale;
        if (!isfinite(ratio) || ratio <= 0) {
            return 0;
        }
        width = fmaxf(width, minimum);
        if (ratio > 1 && width > minimum) {
            ratio = fmaxf(1, ratio * (minimum / width));
        }
        width *= ratio;
    }
    float scale = width / raw;
    return isfinite(scale) && scale > 0 ? scale : 0;
}
static float cross(float ax, float ay, float bx, float by) {
    volatile float a = ax * by, b = ay * bx;
    return a - b;
}
static float area(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b, cr_stock_kdk_point_t c) {
    return cross(b.x - a.x, b.y - a.y, c.x - a.x, c.y - a.y);
}
static int miter(const cr_stock_kdk_path_t *path, float offset, cr_stock_kdk_path_t *out) {
    size_t i;
    float px = 0, py = 0;
    out->count = path->count;
    for (i = 1; i < path->count; ++i) {
        cr_stock_kdk_point_t a = path->points[i - 1], b = path->points[i];
        float dx = b.x - a.x, dy = b.y - a.y;
        volatile float xx = dx * dx, yy = dy * dy;
        float length = sqrtf(xx + yy), nx, ny;
        if (!isfinite(length) || length <= 0) {
            return 0;
        }
        nx = dy * (1.0f / length);
        ny = -dx * (1.0f / length);
        {
            volatile float sx = nx * offset, sy = ny * offset;
            a.x += sx;
            a.y += sy;
            b.x += sx;
            b.y += sy;
        }
        if (i == 1) {
            out->points[0] = a;
        } else {
            cr_stock_kdk_point_t old = out->points[i - 2], end = out->points[i - 1];
            float ox = end.x - old.x, oy = end.y - old.y, bx = b.x - a.x, by = b.y - a.y;
            float d = cross(bx, by, ox, oy);
            if (px * nx + py * ny < -arrow_epsilon) {
                return 0;
            }
            if (fabsf(d) <= arrow_epsilon) {
                out->points[i - 1] = a;
            } else {
                double u = (double)cross(a.y - old.y, a.x - old.x, oy, ox) / d;
                volatile double sx = (double)bx * u, sy = (double)by * u;
                out->points[i - 1] = (cr_stock_kdk_point_t){(float)((double)a.x + sx),
                                                            (float)((double)a.y + sy), a.z};
            }
        }
        out->points[i] = b;
        px = nx;
        py = ny;
    }
    return 1;
}
static int append(cr_stock_kdk_path_t *path, cr_stock_kdk_point_t p) {
    if (!isfinite(p.x) || !isfinite(p.y) || p.z != 0) {
        return 0;
    }
    if (path->count && p.x == path->points[path->count - 1].x &&
        p.y == path->points[path->count - 1].y) {
        return 1;
    }
    if (path->count == CR_STOCK_KDK_MAX_POINTS) {
        return 0;
    }
    path->points[path->count++] = p;
    return 1;
}
typedef struct {
    cr_stock_kdk_point_t points[CR_STOCK_KDK_MAX_POINTS + 7];
    size_t count;
    float distances[CR_STOCK_KDK_MAX_POINTS + 7];
    unsigned char head[CR_STOCK_KDK_MAX_POINTS + 7];
} arrow_side_t;
static cr_stock_kdk_point_t moved(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b, float distance) {
    float dx = b.x - a.x, dy = b.y - a.y;
    float length = sqrtf(dx * dx + dy * dy);
    return (cr_stock_kdk_point_t){a.x + distance * dx / length, a.y + distance * dy / length, a.z};
}
static int emit(cr_stock_kdk_arrow_t *out, size_t a, size_t b, size_t c) {
    if (out->index_count + 3 > 3 * CR_STOCK_KDK_ARROW_TRIANGLES) {
        return 0;
    }
    out->indices[out->index_count++] = (unsigned short)a;
    out->indices[out->index_count++] = (unsigned short)b;
    out->indices[out->index_count++] = (unsigned short)c;
    return 1;
}
static size_t vertices(cr_stock_kdk_arrow_t *out, const arrow_side_t *side) {
    size_t offset = out->vertex_count;
    if (side->count + offset > CR_STOCK_KDK_ARROW_VERTICES) {
        return CR_STOCK_KDK_ARROW_VERTICES;
    }
    memcpy(out->vertices + offset, side->points, side->count * sizeof(*side->points));
    memcpy(out->distances + offset, side->distances, side->count * sizeof(float));
    memcpy(out->head_vertex + offset, side->head, side->count);
    out->vertex_count += side->count;
    return offset;
}
static float distance_squared(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b) {
    float x = b.x - a.x, y = b.y - a.y;
    volatile float xx = x * x, yy = y * y;
    return xx + yy;
}
static int strip(cr_stock_kdk_arrow_t *out, size_t a, size_t ac, size_t b, size_t bc) {
    size_t i = 0, j = 0;
    while (i + 1 < ac || j + 1 < bc) {
        if (j + 1 == bc ||
            (i + 1 < ac && distance_squared(out->vertices[a + i + 1], out->vertices[b + j]) <
                               distance_squared(out->vertices[a + i], out->vertices[b + j + 1]))) {
            if (!emit(out, a + i, b + j, a + i + 1)) {
                return 0;
            }
            ++i;
        } else {
            if (!emit(out, a + i, b + j, b + j + 1)) {
                return 0;
            }
            ++j;
        }
    }
    return 1;
}
static int normalize(cr_stock_kdk_point_t *v) {
    float length = sqrtf(v->x * v->x + v->y * v->y + v->z * v->z);
    if (!isfinite(length) || length == 0) {
        return 0;
    }
    v->x /= length;
    v->y /= length;
    v->z /= length;
    return 1;
}
static void face_normals(cr_stock_kdk_arrow_t *out, size_t first, size_t last, size_t first_vertex,
                         size_t last_vertex) {
    size_t i, j;
    for (i = first; i < last; i += 3) {
        cr_stock_kdk_point_t a = out->vertices[out->indices[i]],
                             b = out->vertices[out->indices[i + 1]],
                             c = out->vertices[out->indices[i + 2]];
        float bx = b.x - a.x, by = b.y - a.y, bz = b.z - a.z, cx = c.x - a.x, cy = c.y - a.y,
              cz = c.z - a.z;
        cr_stock_kdk_point_t n = {by * cz - bz * cy, bz * cx - bx * cz, bx * cy - by * cx};
        if (!normalize(&n)) {
            continue;
        }
        for (j = 0; j < 3; ++j) {
            cr_stock_kdk_point_t *v = out->normals + out->indices[i + j];
            v->x += n.x;
            v->y += n.y;
            v->z += n.z;
        }
    }
    for (i = first_vertex; i < last_vertex; ++i) {
        normalize(out->normals + i);
    }
}
static int volume(cr_stock_kdk_arrow_t *out, const cr_stock_kdk_path_t *left,
                  const cr_stock_kdk_path_t *right, float width, float head_width, float height,
                  float bevel) {
    arrow_side_t upper_left = {0}, upper_right = {0}, outer_left = {0}, outer_right = {0},
                 lower_left, lower_right;
    size_t i, n = left->count, ul, ur, ol, orr, ll, lr, start, tail;
    cr_stock_kdk_point_t a, b, head_left, head_right, trim_left, trim_right, center;
    static const unsigned char rear_faces[] = {0, 6, 1, 6, 7, 1, 1, 7, 2, 7, 8, 2, 8, 3, 2,
                                               8, 4, 3, 9, 5, 8, 5, 4, 8, 6, 9, 8, 6, 8, 7};
    for (i = 0; i < out->top_count / 2 + 1; ++i) {
        upper_left.points[upper_left.count++] = out->top[i];
    }
    for (i = out->top_count; i > out->top_count / 2; --i) {
        upper_right.points[upper_right.count++] = out->top[i - 1];
    }
    for (i = 0; i + 1 < n; ++i) {
        outer_left.points[outer_left.count++] = left->points[i];
        outer_right.points[outer_right.count++] = right->points[i];
    }
    a = left->points[n - 1];
    b = right->points[n - 1];
    head_left = moved(a, b, -(head_width - width) * .5f);
    head_right = moved(b, a, -(head_width - width) * .5f);
    trim_left = moved(out->tip, head_left, bevel);
    trim_right = moved(out->tip, head_right, bevel);
    center = (cr_stock_kdk_point_t){(trim_left.x + trim_right.x) * .5f,
                                    (trim_left.y + trim_right.y) * .5f, 0};
    outer_left.points[outer_left.count++] = moved(a, left->points[n - 2], bevel);
    outer_left.points[outer_left.count++] = a;
    outer_left.points[outer_left.count++] = moved(a, head_left, bevel);
    outer_left.points[outer_left.count++] = moved(head_left, a, bevel);
    outer_left.points[outer_left.count++] = head_left;
    outer_left.points[outer_left.count++] = moved(head_left, out->tip, bevel);
    outer_left.points[outer_left.count++] = trim_left;
    outer_left.points[outer_left.count++] = center;
    outer_right.points[outer_right.count++] = moved(b, right->points[n - 2], bevel);
    outer_right.points[outer_right.count++] = b;
    outer_right.points[outer_right.count++] = moved(b, head_right, bevel);
    outer_right.points[outer_right.count++] = moved(head_right, b, bevel);
    outer_right.points[outer_right.count++] = head_right;
    outer_right.points[outer_right.count++] = moved(head_right, out->tip, bevel);
    outer_right.points[outer_right.count++] = trim_right;
    outer_right.points[outer_right.count++] = center;
    for (i = 0; i < upper_left.count; ++i) {
        upper_left.distances[i] = upper_right.distances[i] =
            i < n ? out->body_distances[i] : out->body_distances[n - 1];
        upper_left.head[i] = upper_right.head[i] = i >= n;
        if (i + 1 == upper_left.count) {
            float dx = out->tip.x - out->body.points[n - 1].x,
                  dy = out->tip.y - out->body.points[n - 1].y;
            upper_left.distances[i] = upper_right.distances[i] =
                out->body_distances[n - 1] + sqrtf(dx * dx + dy * dy);
        }
    }
    for (i = 0; i < outer_left.count; ++i) {
        float dx = out->tip.x - out->body.points[n - 1].x,
              dy = out->tip.y - out->body.points[n - 1].y;
        float length = sqrtf(dx * dx + dy * dy);
        if (i < n - 1) {
            outer_left.distances[i] = outer_right.distances[i] = out->body_distances[i];
        } else {
            outer_left.distances[i] = out->body_distances[n - 1] +
                                      ((outer_left.points[i].x - out->body.points[n - 1].x) * dx +
                                       (outer_left.points[i].y - out->body.points[n - 1].y) * dy) /
                                          length;
            outer_right.distances[i] =
                out->body_distances[n - 1] +
                ((outer_right.points[i].x - out->body.points[n - 1].x) * dx +
                 (outer_right.points[i].y - out->body.points[n - 1].y) * dy) /
                    length;
        }
        outer_left.head[i] = outer_right.head[i] = i > n;
        outer_left.points[i].z = height;
    }
    for (i = 0; i < outer_right.count; ++i) {
        outer_right.points[i].z = height;
    }
    lower_left = outer_left;
    lower_right = outer_right;
    for (i = 0; i < lower_left.count; ++i) {
        lower_left.points[i].z -= height;
    }
    for (i = 0; i < lower_right.count; ++i) {
        lower_right.points[i].z -= height;
    }
    ur = vertices(out, &upper_right);
    ul = vertices(out, &upper_left);
    ol = vertices(out, &outer_left);
    ll = vertices(out, &lower_left);
    lr = vertices(out, &lower_right);
    orr = vertices(out, &outer_right);
    if (out->vertex_count >= CR_STOCK_KDK_ARROW_VERTICES) {
        return 0;
    }
    for (i = 0; i < ol; ++i) {
        out->normals[i] = (cr_stock_kdk_point_t){0, 0, 1};
    }
    if (!strip(out, ul, upper_left.count, ur, upper_right.count)) {
        return 0;
    }
    start = out->index_count;
    if (!strip(out, ll, lower_left.count, ol, outer_left.count)) {
        return 0;
    }
    face_normals(out, start, out->index_count, ol, lr);
    for (i = 0; i < lower_left.count; ++i) {
        out->normals[ll + i] = out->normals[ol + i];
    }
    start = out->index_count;
    if (!strip(out, orr, outer_right.count, lr, lower_right.count)) {
        return 0;
    }
    face_normals(out, start, out->index_count, lr, out->vertex_count);
    for (i = 0; i < outer_right.count; ++i) {
        out->normals[orr + i] = out->normals[lr + i];
    }
    if (!strip(out, ol, outer_left.count, ul, upper_left.count) ||
        !strip(out, ur, upper_right.count, orr, outer_right.count)) {
        return 0;
    }
    {
        arrow_side_t rear = {0};
        cr_stock_kdk_point_t p = left->points[0], q = right->points[0];
        cr_stock_kdk_point_t tl = out->top[0], tr = out->top[out->top_count - 1];
        cr_stock_kdk_point_t back_l = moved(
            tl,
            (cr_stock_kdk_point_t){tl.x + out->body.points[1].x - out->body.points[0].x,
                                   tl.y + out->body.points[1].y - out->body.points[0].y, tl.z},
            -bevel);
        cr_stock_kdk_point_t back_r = moved(
            tr,
            (cr_stock_kdk_point_t){tr.x + out->body.points[1].x - out->body.points[0].x,
                                   tr.y + out->body.points[1].y - out->body.points[0].y, tr.z},
            -bevel);
        p.z = 0;
        rear.points[rear.count++] = p;
        p.z = height;
        rear.points[rear.count++] = p;
        rear.points[rear.count++] = tl;
        rear.points[rear.count++] = tr;
        q.z = height;
        rear.points[rear.count++] = q;
        q.z = 0;
        rear.points[rear.count++] = q;
        back_l.z = 0;
        rear.points[rear.count++] = back_l;
        back_l.z = height;
        rear.points[rear.count++] = back_l;
        back_r.z = height;
        rear.points[rear.count++] = back_r;
        back_r.z = 0;
        rear.points[rear.count++] = back_r;
        for (i = 6; i < rear.count; ++i) {
            rear.distances[i] = -bevel;
        }
        tail = vertices(out, &rear);
        if (tail >= CR_STOCK_KDK_ARROW_VERTICES) {
            return 0;
        }
        start = out->index_count;
        for (i = 0; i < sizeof(rear_faces); i += 3) {
            if (!emit(out, tail + rear_faces[i], tail + rear_faces[i + 1],
                      tail + rear_faces[i + 2])) {
                return 0;
            }
        }
        out->normals[tail] = out->normals[tail + 1] = out->normals[ol];
        out->normals[tail + 2] = out->normals[tail + 3] = (cr_stock_kdk_point_t){0, 0, 1};
        out->normals[tail + 4] = out->normals[tail + 5] = out->normals[lr];
        {
            cr_stock_kdk_point_t rear_normal = {out->body.points[0].x - out->body.points[1].x,
                                                out->body.points[0].y - out->body.points[1].y, 0};
            if (!normalize(&rear_normal)) {
                return 0;
            }
            for (i = 6; i < 10; ++i) {
                out->normals[tail + i] = rear_normal;
            }
        }
    }
    {
        /* Saved native ea8c50 writes the head direction over the first lower
         * right normal. Preserve that observed quirk;
         * rear closure normals retain their independently assigned values. */
        cr_stock_kdk_point_t direction = {out->tip.x - out->body.points[out->body.count - 1].x,
                                          out->tip.y - out->body.points[out->body.count - 1].y, 0};
        if (!normalize(&direction)) {
            return 0;
        }
        out->normals[lr] = direction;
    }
    return 1;
}
static int simple_contour(const cr_stock_kdk_point_t *p, size_t count) {
    size_t i, j;
    for (i = 0; i < count; ++i) {
        for (j = i + 1; j < count; ++j) {
            cr_stock_kdk_point_t a = p[i], b = p[(i + 1) % count], c = p[j], d = p[(j + 1) % count];
            float ax = b.x - a.x, ay = b.y - a.y, bx = d.x - c.x, by = d.y - c.y;
            float denominator = cross(ax, ay, bx, by), t, u;
            if (j == i + 1 || (i == 0 && j + 1 == count)) {
                continue;
            }
            if (fabsf(denominator) <= arrow_epsilon) {
                if (fabsf(area(a, b, c)) <= arrow_epsilon &&
                    fmaxf(fminf(a.x, b.x), fminf(c.x, d.x)) <=
                        fminf(fmaxf(a.x, b.x), fmaxf(c.x, d.x)) &&
                    fmaxf(fminf(a.y, b.y), fminf(c.y, d.y)) <=
                        fminf(fmaxf(a.y, b.y), fmaxf(c.y, d.y))) {
                    return 0;
                }
                continue;
            }
            t = cross(c.x - a.x, c.y - a.y, bx, by) / denominator;
            u = cross(c.x - a.x, c.y - a.y, ax, ay) / denominator;
            if (t >= 0 && t <= 1 && u >= 0 && u <= 1) {
                return 0;
            }
        }
    }
    return 1;
}
static int body_distances(cr_stock_kdk_arrow_t *out) {
    size_t i;
    out->body_distances[0] = 0;
    for (i = 1; i < out->body.count; ++i) {
        float length = sqrtf(distance_squared(out->body.points[i - 1], out->body.points[i]));
        if (!isfinite(length) || length <= 0) {
            return 0;
        }
        out->body_distances[i] = out->body_distances[i - 1] + length;
    }
    return 1;
}
static int build_shape(cr_stock_kdk_arrow_t *out, float width, float head_width, float height,
                       float bevel, uint32_t color) {
    cr_stock_kdk_path_t left, right;
    cr_stock_kdk_point_t nominal[CR_STOCK_KDK_ARROW_POINTS];
    size_t i, n;
    float dx = out->tip.x - out->body.points[out->body.count - 1].x;
    float dy = out->tip.y - out->body.points[out->body.count - 1].y;
    float length = sqrtf(dx * dx + dy * dy);
    if (!isfinite(length) || length <= 0 || !body_distances(out)) {
        return 0;
    }
    if (!miter(&out->body, -width * .5f, &left) || !miter(&out->body, width * .5f, &right)) {
        return 0;
    }
    n = 0;
    for (i = 0; i < left.count; ++i) {
        nominal[n++] = left.points[i];
    }
    nominal[n++] = (cr_stock_kdk_point_t){
        out->body.points[out->body.count - 1].x - dy / length * head_width * .5f,
        out->body.points[out->body.count - 1].y + dx / length * head_width * .5f, 0};
    nominal[n++] = out->tip;
    nominal[n++] = (cr_stock_kdk_point_t){
        out->body.points[out->body.count - 1].x + dy / length * head_width * .5f,
        out->body.points[out->body.count - 1].y - dx / length * head_width * .5f, 0};
    for (i = right.count; i; --i) {
        nominal[n++] = right.points[i - 1];
    }
    memcpy(out->outline, nominal, n * sizeof(nominal[0]));
    out->top_count = n;
    for (i = 0; i < n; ++i) {
        cr_stock_kdk_point_t p = nominal[i];
        float nx, ny;
        if (i == 0) {
            nx = left.points[1].y - left.points[0].y;
            ny = left.points[0].x - left.points[1].x;
        } else if (i == n - 1) {
            nx = nominal[i].y - nominal[i - 1].y;
            ny = nominal[i - 1].x - nominal[i].x;
        } else {
            cr_stock_kdk_point_t a = nominal[i - 1], b = nominal[i + 1];
            float ax = p.y - a.y, ay = a.x - p.x, bx = b.y - p.y, by = p.x - b.x;
            float al = sqrtf(ax * ax + ay * ay), bl = sqrtf(bx * bx + by * by), den;
            if (al <= 0 || bl <= 0) {
                return 0;
            }
            ax /= al;
            ay /= al;
            bx /= bl;
            by /= bl;
            den = 1 + ax * bx + ay * by;
            if (den <= arrow_epsilon) {
                return 0;
            }
            out->top[i] = (cr_stock_kdk_point_t){p.x + bevel * (ax + bx) / den,
                                                 p.y + bevel * (ay + by) / den, height + bevel};
            continue;
        }
        length = sqrtf(nx * nx + ny * ny);
        if (length <= 0) {
            return 0;
        }
        out->top[i] = (cr_stock_kdk_point_t){p.x + bevel * nx / length, p.y + bevel * ny / length,
                                             height + bevel};
    }
    for (i = 0; i < out->body.count; ++i) {
        out->body.points[i].z = height;
    }
    out->tip.z = height;
    out->color = color;
    if (!volume(out, &left, &right, width, head_width, height, bevel)) {
        return 0;
    }
    for (i = 0; i < out->vertex_count; ++i) {
        cr_stock_kdk_point_t p = out->vertices[i], normal = out->normals[i];
        float length = normal.x * normal.x + normal.y * normal.y + normal.z * normal.z;
        if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z) || !isfinite(length) ||
            fabsf(length - 1) > 1e-4f) {
            return 0;
        }
    }
    return 1;
}
static int build(const cr_stock_kdk_t *doc, float scale, const cr_stock_kdk_road_t *roads,
                 size_t count, size_t entrance, size_t exit, cr_stock_kdk_arrow_t *out) {
    const cr_stock_kdk_entry_t *color = cr_stock_kdk_find(doc, "RecommendedArrowColor");
    const cr_stock_kdk_entry_t *map_color = cr_stock_kdk_find(doc, "UseRouteColorFromMapConfig");
    const cr_stock_kdk_entry_t *use3d = cr_stock_kdk_find(doc, "ArrowUse3DArrow");
    float width, head_width, head_length, height, bevel, dx, dy, length;
    size_t i, n;
    out->failure = "arrow-input";
    if (!roads || count < 2 || count > CR_STOCK_KDK_MAX_ROADS || entrance >= count ||
        exit >= count || entrance == exit || !map_color || map_color->type != CR_STOCK_BOOL ||
        map_color->count != 1 || map_color->numbers[0] != 0 || !color ||
        color->type != CR_STOCK_COLOR || color->count != 1 || !use3d ||
        use3d->type != CR_STOCK_BOOL || use3d->count != 1 || use3d->numbers[0] != 1 ||
        !scaled_size(doc, "ArrowLineWidth", scale, &width) ||
        !scaled_size(doc, "ArrowHeadWidth", scale, &head_width) ||
        !scaled_size(doc, "ArrowHeadLength", scale, &head_length) ||
        !scaled_size(doc, "ArrowHeight", scale, &height) ||
        !scaled_size(doc, "ArrowBevelRadius", scale, &bevel) || width <= 2 * bevel ||
        head_width <= width) {
        return 0;
    }
    out->failure = "arrow-axis";
    for (i = 0; i < 2; ++i) {
        const cr_stock_kdk_path_t *p = &roads[i ? exit : entrance].axis;
        if (roads[i ? exit : entrance].road_class >= CR_STOCK_KDK_ROAD_CLASSES || p->count < 2 ||
            p->count > CR_STOCK_KDK_MAX_POINTS || p->points[0].x != 0 || p->points[0].y != 0 ||
            p->points[0].z != 0) {
            return 0;
        }
        {
            size_t j;
            for (j = 1; j < p->count; ++j) {
                if (p->points[j].x == p->points[j - 1].x && p->points[j].y == p->points[j - 1].y) {
                    return 0;
                }
            }
        }
    }
    out->failure = "arrow-head-room";
    {
        const cr_stock_kdk_path_t *axis = &roads[exit].axis;
        cr_stock_kdk_point_t tip = axis->points[axis->count - 1];
        size_t start = axis->count - 2;
        while (start > 0) {
            cr_stock_kdk_point_t a = axis->points[start - 1], b = axis->points[start];
            if (fabsf(area(a, b, tip)) > arrow_epsilon ||
                (b.x - a.x) * (tip.x - b.x) + (b.y - a.y) * (tip.y - b.y) <= 0) {
                break;
            }
            --start;
        }
        if (hypotf(tip.x - axis->points[start].x, tip.y - axis->points[start].y) <=
            head_length + width) {
            return 0;
        }
    }
    out->failure = "arrow-capacity";
    for (i = roads[entrance].axis.count; i; --i) {
        if (!append(&out->body, roads[entrance].axis.points[i - 1])) {
            return 0;
        }
    }
    for (i = 0; i < roads[exit].axis.count; ++i) {
        if (!append(&out->body, roads[exit].axis.points[i])) {
            return 0;
        }
    }
    /* Drop collinear axis samples as native eb3ac8 does in this flat subset. */
    for (i = 1; i + 1 < out->body.count;) {
        cr_stock_kdk_point_t a = out->body.points[i - 1], b = out->body.points[i],
                             c = out->body.points[i + 1];
        if (fabsf(area(a, b, c)) <= arrow_epsilon &&
            (b.x - a.x) * (c.x - b.x) + (b.y - a.y) * (c.y - b.y) > 0) {
            memmove(out->body.points + i, out->body.points + i + 1,
                    (out->body.count - i - 1) * sizeof(*out->body.points));
            --out->body.count;
        } else {
            ++i;
        }
    }
    out->failure = "arrow-head-room";
    n = out->body.count;
    out->tip = out->body.points[n - 1];
    dx = out->tip.x - out->body.points[n - 2].x;
    dy = out->tip.y - out->body.points[n - 2].y;
    length = sqrtf(dx * dx + dy * dy);
    if (!isfinite(length) || length <= head_length + width) {
        return 0;
    }
    out->body.points[n - 1].x -= head_length * dx / length;
    out->body.points[n - 1].y -= head_length * dy / length;
    out->failure = "arrow-corner-room";
    if (!smooth_obtuse(&out->body, width + 2 * bevel)) {
        return 0;
    }
    out->failure = "arrow-shape";
    if (!build_shape(out, width, head_width, height, bevel, color->colors[0])) {
        return 0;
    }
    out->failure = "arrow-contour";
    if (!simple_contour(out->outline, out->top_count)) {
        return 0;
    }
    out->failure = NULL;
    return 1;
}

int cr_stock_kdk_arrow_build(const cr_stock_kdk_t *doc, float scale,
                             const cr_stock_kdk_road_t *roads, size_t count, size_t entrance,
                             size_t exit, cr_stock_kdk_arrow_t *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!build(doc, scale, roads, count, entrance, exit, out)) {
        const char *failure = out->failure;
        memset(out, 0, sizeof(*out));
        out->failure = failure;
        return 0;
    }
    return 1;
}

static int copy_body(const cr_stock_kdk_path_t *body, float outer_width,
                     cr_stock_kdk_arrow_t *out) {
    size_t i;
    if (!body || body->count < 2 || body->count > CR_STOCK_KDK_MAX_POINTS) {
        return 0;
    }
    for (i = 0; i < body->count; ++i) {
        if (!append(&out->body, body->points[i])) {
            return 0;
        }
    }
    if (out->body.count < 2) {
        return 0;
    }
    for (i = 1; i + 1 < out->body.count;) {
        cr_stock_kdk_point_t a = out->body.points[i - 1], b = out->body.points[i],
                             c = out->body.points[i + 1];
        float ax = b.x - a.x, ay = b.y - a.y, bx = c.x - b.x, by = c.y - b.y;
        float scale = sqrtf((ax * ax + ay * ay) * (bx * bx + by * by));
        /* The live source joins analytic lines/arcs in binary32. Remove
         * numerically collinear samples by angle, so native miter intersections
         * do not amplify a rounded tangent join into a reversed side edge.
         * This input cleanup does not change the native reference builder. */
        float dot = ax * bx + ay * by;
        float reach =
            scale + dot > 0 ? outer_width * .5f * fabsf(area(a, b, c)) / (scale + dot) : 0;
        float in_length = sqrtf(ax * ax + ay * ay), out_length = sqrtf(bx * bx + by * by);
        /* A moving cut may end inside the last miter's longitudinal reach.
         * Remove that interior sample before its inner side reaches/reverses
         * the cap. Keep the exact cut endpoints and source order. */
        int cut_overlap = (i == 1 && in_length <= reach + arrow_epsilon) ||
                          (i + 2 == out->body.count && out_length <= reach + arrow_epsilon);
        float coordinate_scale =
            fmaxf(1, fmaxf(fmaxf(fabsf(a.x), fabsf(a.y)),
                           fmaxf(fmaxf(fabsf(b.x), fabsf(b.y)), fmaxf(fabsf(c.x), fabsf(c.y)))));
        float coordinate_error = 4 * FLT_EPSILON * coordinate_scale;
        /* Rotating a long connector and cutting its final short segment can
         * magnify binary32 endpoint error into an apparent small bend. Bound
         * collinearity by coordinate precision as well as angular precision. */
        float collinear_error =
            arrow_epsilon * fmaxf(1, scale) + coordinate_error * (in_length + out_length);
        if ((fabsf(area(a, b, c)) <= collinear_error && dot > 0) || cut_overlap) {
            memmove(out->body.points + i, out->body.points + i + 1,
                    (out->body.count - i - 1) * sizeof(b));
            --out->body.count;
        } else {
            ++i;
        }
    }
    return body_distances(out);
}
int cr_stock_kdk_arrow_from_body(const cr_stock_kdk_t *doc, float scale,
                                 const cr_stock_kdk_path_t *body, cr_stock_kdk_arrow_t *out) {
    const cr_stock_kdk_entry_t *color = cr_stock_kdk_find(doc, "RecommendedArrowColor");
    float width, head_width, head_length, height, bevel, length, dx, dy;
    size_t n;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!color || color->type != CR_STOCK_COLOR || color->count != 1 ||
        !scaled_size(doc, "ArrowLineWidth", scale, &width) ||
        !scaled_size(doc, "ArrowHeadWidth", scale, &head_width) ||
        !scaled_size(doc, "ArrowHeadLength", scale, &head_length) ||
        !scaled_size(doc, "ArrowHeight", scale, &height) ||
        !scaled_size(doc, "ArrowBevelRadius", scale, &bevel) || width <= 2 * bevel ||
        head_width <= width || !copy_body(body, width + 2 * bevel, out)) {
        goto fail;
    }
    n = out->body.count;
    dx = out->body.points[n - 1].x - out->body.points[n - 2].x;
    dy = out->body.points[n - 1].y - out->body.points[n - 2].y;
    length = sqrtf(dx * dx + dy * dy);
    if (!isfinite(length) || length <= 0) {
        goto fail;
    }
    cr_stock_kdk_point_t tip = {out->body.points[n - 1].x + head_length * dx / length,
                                out->body.points[n - 1].y + head_length * dy / length, 0};
    return cr_stock_arrow_from_parameters(body, &tip, width, head_width, height, bevel,
                                          color->colors[0], out);
fail:
    memset(out, 0, sizeof(*out));
    return 0;
}
int cr_stock_arrow_from_parameters(const cr_stock_kdk_path_t *body, const cr_stock_kdk_point_t *tip,
                                   float width, float head_width, float height, float bevel,
                                   uint32_t color, cr_stock_kdk_arrow_t *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!tip || !isfinite(tip->x) || !isfinite(tip->y) || tip->z != 0 || !isfinite(width) ||
        !isfinite(head_width) || !isfinite(height) || !isfinite(bevel) || bevel <= 0 ||
        width <= 2 * bevel || head_width <= width || height <= 0 ||
        !copy_body(body, width + 2 * bevel, out)) {
        goto fail;
    }
    out->tip = *tip;
    if (!build_shape(out, width, head_width, height, bevel, color)) {
        goto fail;
    }
    return 1;
fail:
    memset(out, 0, sizeof(*out));
    return 0;
}
/* Proximity of the native contour cleanups (literals at EAB598, EAA46C). */
static const float contour_proximity = 0.1f;
/* Binary64 literal at EB3CB8. */
static const double collinear_area = 0.1;
/* The trailing loops of EAB37C and EAA070: from the end, a point within the
 * proximity of its predecessor on both axes is dropped while more than two
 * remain. */
static void drop_near(cr_stock_kdk_path_t *path) {
    for (size_t k = path->count - 1; k > 0 && path->count > 2; --k) {
        cr_stock_kdk_point_t a = path->points[k - 1], b = path->points[k];
        if (fabsf(b.x - a.x) <= contour_proximity && fabsf(b.y - a.y) <= contour_proximity) {
            memmove(path->points + k, path->points + k + 1,
                    (path->count - k - 1) * sizeof(path->points[0]));
            --path->count;
        }
    }
}
/* EB3AC8: drops an interior point between its neighbours on both axes, at
 * their height, whose triangle with them is below the proximity. */
static void drop_collinear(cr_stock_kdk_path_t *path) {
    for (size_t i = 1; i + 1 < path->count;) {
        cr_stock_kdk_point_t a = path->points[i - 1], b = path->points[i], c = path->points[i + 1];
        int between = ((a.x <= b.x && b.x <= c.x) || (a.x >= b.x && b.x >= c.x)) &&
                      ((a.y <= b.y && b.y <= c.y) || (a.y >= b.y && b.y >= c.y)) && a.z == b.z &&
                      b.z == c.z;
        if (between) {
            volatile float first = (c.y - a.y) * (b.x - a.x);
            float twice = (b.y - a.y) * (c.x - a.x) - first;
            if ((double)fabsf(twice) < collinear_area) {
                memmove(path->points + i, path->points + i + 1,
                        (path->count - i - 1) * sizeof(path->points[0]));
                --path->count;
                continue;
            }
        }
        ++i;
    }
}
/* EAA070 offset: one side contour of the shaft, cleaned up as native. */
static int shaft_contour(const cr_stock_kdk_path_t *path, float offset, cr_stock_kdk_path_t *out) {
    if (!miter(path, offset, out)) {
        return 0;
    }
    drop_collinear(out);
    drop_near(out);
    return out->count >= 2;
}
/* The rails of EA9E84, walked from their ends: a step along `a` while its
 * next point is no farther from the current `b` point than the reverse. */
static int strip_back(cr_stock_kdk_arrow_t *out, size_t a, size_t ac, size_t b, size_t bc) {
    size_t i = ac - 1, j = bc - 1;
    while (i || j) {
        if (!j || (i && distance_squared(out->vertices[a + i - 1], out->vertices[b + j]) <=
                            distance_squared(out->vertices[a + i], out->vertices[b + j - 1]))) {
            if (!emit(out, a + i - 1, b + j, a + i)) {
                return 0;
            }
            --i;
        } else {
            if (!emit(out, a + i, b + j - 1, b + j)) {
                return 0;
            }
            --j;
        }
    }
    return 1;
}
static size_t contour_vertices(cr_stock_kdk_arrow_t *out, const cr_stock_kdk_path_t *path,
                               float z) {
    size_t offset = out->vertex_count;
    if (path->count > CR_STOCK_KDK_ARROW_VERTICES - offset) {
        return CR_STOCK_KDK_ARROW_VERTICES;
    }
    for (size_t i = 0; i < path->count; ++i) {
        size_t k = i < out->body.count ? i : out->body.count - 1;
        out->vertices[offset + i] = (cr_stock_kdk_point_t){path->points[i].x, path->points[i].y, z};
        out->distances[offset + i] = out->body_distances[k];
    }
    out->vertex_count += path->count;
    return offset;
}
int cr_stock_arrow_shaft_from_parameters(const cr_stock_kdk_path_t *body,
                                         const cr_stock_kdk_point_t *tip, float width, float height,
                                         float bevel, uint32_t color, cr_stock_kdk_arrow_t *out) {
    static const unsigned char rear_faces[] = {0, 6, 1, 6, 7, 1, 1, 7, 2, 7, 8, 2, 8, 3, 2,
                                               8, 4, 3, 9, 5, 8, 5, 4, 8, 6, 9, 8, 6, 8, 7};
    cr_stock_kdk_path_t outer[2], inner[2];
    size_t ur, ul, ol, ll, lr, orr, tail, start, i;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!body || !tip || body->count < 2 || body->count > CR_STOCK_KDK_MAX_POINTS ||
        !isfinite(tip->x) || !isfinite(tip->y) || !isfinite(tip->z) || !isfinite(width) ||
        !isfinite(height) || !isfinite(bevel) || bevel <= 0 || width <= 2 * bevel || height <= 0) {
        goto fail;
    }
    for (i = 0; i < body->count; ++i) {
        cr_stock_kdk_point_t p = body->points[i];
        if (!isfinite(p.x) || !isfinite(p.y) || p.z != 0) {
            goto fail;
        }
        out->body.points[i] = p;
    }
    out->body.count = body->count;
    /* EAB37C cleans the body before choosing the builder. */
    drop_near(&out->body);
    drop_collinear(&out->body);
    if (!body_distances(out) || !shaft_contour(&out->body, -width * .5f, &outer[0]) ||
        !shaft_contour(&out->body, width * .5f, &outer[1]) ||
        !shaft_contour(&outer[0], bevel, &inner[0]) ||
        !shaft_contour(&outer[1], -bevel, &inner[1])) {
        goto fail;
    }
    ur = contour_vertices(out, &inner[1], height + bevel);
    ul = contour_vertices(out, &inner[0], height + bevel);
    ol = contour_vertices(out, &outer[0], height);
    ll = contour_vertices(out, &outer[0], 0);
    lr = contour_vertices(out, &outer[1], 0);
    orr = contour_vertices(out, &outer[1], height);
    if (orr >= CR_STOCK_KDK_ARROW_VERTICES) {
        goto fail;
    }
    for (i = 0; i < ol; ++i) {
        out->normals[i] = (cr_stock_kdk_point_t){0, 0, 1};
    }
    if (!strip_back(out, ul, inner[0].count, ur, inner[1].count)) {
        goto fail;
    }
    start = out->index_count;
    if (!strip_back(out, ll, outer[0].count, ol, outer[0].count)) {
        goto fail;
    }
    face_normals(out, start, out->index_count, ol, lr);
    for (i = 0; i < outer[0].count; ++i) {
        out->normals[ll + i] = out->normals[ol + i];
    }
    start = out->index_count;
    if (!strip_back(out, orr, outer[1].count, lr, outer[1].count)) {
        goto fail;
    }
    face_normals(out, start, out->index_count, lr, out->vertex_count);
    for (i = 0; i < outer[1].count; ++i) {
        out->normals[orr + i] = out->normals[lr + i];
    }
    if (!strip_back(out, ol, outer[0].count, ul, inner[0].count) ||
        !strip_back(out, ur, inner[1].count, orr, outer[1].count)) {
        goto fail;
    }
    {
        /* The rear closure of the 3D arrow: the end of each contour, then
         * the top edge moved back by the bevel at height and on the ground. */
        cr_stock_kdk_point_t rear[10], back = {out->body.points[0].x - out->body.points[1].x,
                                               out->body.points[0].y - out->body.points[1].y, 0};
        if (!normalize(&back) || out->vertex_count + 10 > CR_STOCK_KDK_ARROW_VERTICES) {
            goto fail;
        }
        cr_stock_kdk_point_t tl = out->vertices[ul], tr = out->vertices[ur];
        cr_stock_kdk_point_t bl = {tl.x + bevel * back.x, tl.y + bevel * back.y, 0},
                             br = {tr.x + bevel * back.x, tr.y + bevel * back.y, 0};
        rear[0] = out->vertices[ll];
        rear[1] = out->vertices[ol];
        rear[2] = tl;
        rear[3] = tr;
        rear[4] = out->vertices[orr];
        rear[5] = out->vertices[lr];
        rear[6] = bl;
        bl.z = height;
        rear[7] = bl;
        br.z = height;
        rear[8] = br;
        br.z = 0;
        rear[9] = br;
        tail = out->vertex_count;
        for (i = 0; i < 10; ++i) {
            out->vertices[tail + i] = rear[i];
            out->distances[tail + i] = i < 6 ? 0 : -bevel;
            out->normals[tail + i] = i < 2   ? out->normals[ol]
                                     : i < 4 ? (cr_stock_kdk_point_t){0, 0, 1}
                                     : i < 6 ? out->normals[lr]
                                             : back;
        }
        out->vertex_count += 10;
        for (i = 0; i < sizeof(rear_faces); i += 3) {
            if (!emit(out, tail + rear_faces[i], tail + rear_faces[i + 1],
                      tail + rear_faces[i + 2])) {
                goto fail;
            }
        }
    }
    {
        /* EA8C50 writes the head direction over the first lower right
         * normal; here the tip is the unset one and the body lies at the
         * height, as ExitView passes it. */
        cr_stock_kdk_point_t last = out->body.points[out->body.count - 1],
                             direction = {tip->x - last.x, tip->y - last.y, tip->z - height};
        if (!normalize(&direction)) {
            goto fail;
        }
        out->normals[lr] = direction;
    }
    for (i = 0; i < out->body.count; ++i) {
        out->body.points[i].z = height;
    }
    out->tip = out->body.points[out->body.count - 1];
    out->top_count = 0;
    out->color = color;
    return 1;
fail:
    memset(out, 0, sizeof(*out));
    return 0;
}
int cr_stock_kdk_shaft_from_body(const cr_stock_kdk_t *doc, float scale,
                                 const cr_stock_kdk_path_t *body, cr_stock_kdk_arrow_t *out) {
    cr_stock_kdk_path_t left, right;
    float width, height, bevel;
    size_t i, j, end;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!scaled_size(doc, "ArrowLineWidth", scale, &width) ||
        !scaled_size(doc, "ArrowHeight", scale, &height) ||
        !scaled_size(doc, "ArrowBevelRadius", scale, &bevel) || width <= 2 * bevel ||
        !copy_body(body, width + 2 * bevel, out) || !miter(&out->body, -width * .5f, &left) ||
        !miter(&out->body, width * .5f, &right)) {
        goto fail;
    }
    for (i = 0; i < out->body.count; ++i) {
        cr_stock_kdk_point_t l = left.points[i], r = right.points[i];
        float nx = r.x - l.x, ny = r.y - l.y, length = sqrtf(nx * nx + ny * ny);
        if (!isfinite(length) || length <= 0) {
            goto fail;
        }
        nx /= length;
        ny /= length;
        for (j = 0; j < 6; ++j) {
            cr_stock_kdk_point_t p = j < 3 ? l : r, n = {0, 0, 1};
            p.z = (j == 0 || j == 5) ? 0 : (j == 2 || j == 3) ? height + bevel : height;
            if (j == 2) {
                p.x += bevel * nx;
                p.y += bevel * ny;
            }
            if (j == 3) {
                p.x -= bevel * nx;
                p.y -= bevel * ny;
            }
            if (j < 2) {
                n = (cr_stock_kdk_point_t){-nx, -ny, 0};
            }
            if (j > 3) {
                n = (cr_stock_kdk_point_t){nx, ny, 0};
            }
            out->vertices[out->vertex_count] = p;
            out->distances[out->vertex_count] = out->body_distances[i];
            out->normals[out->vertex_count++] = n;
        }
        if (i) {
            for (j = 0; j < 5; ++j) {
                size_t a = 6 * (i - 1) + j, b = a + 1, c = 6 * i + j, d = c + 1;
                if (!emit(out, a, b, c) || !emit(out, b, d, c)) {
                    goto fail;
                }
            }
        }
    }
    for (end = 0; end < 2; ++end) {
        size_t at = out->vertex_count, source = end ? 6 * (out->body.count - 1) : 0;
        cr_stock_kdk_point_t a = out->body.points[end ? out->body.count - 2 : 1],
                             b = out->body.points[end ? out->body.count - 1 : 0],
                             n = {b.x - a.x, b.y - a.y, 0};
        if (!normalize(&n)) {
            goto fail;
        }
        for (j = 0; j < 6; ++j) {
            out->vertices[out->vertex_count] = out->vertices[source + j];
            out->distances[out->vertex_count] = out->distances[source + j];
            out->normals[out->vertex_count++] = n;
        }
        for (j = 1; j + 1 < 6; ++j) {
            if (!emit(out, at, at + (end ? j : j + 1), at + (end ? j + 1 : j))) {
                goto fail;
            }
        }
    }
    out->tip = out->body.points[out->body.count - 1];
    return 1;
fail:
    memset(out, 0, sizeof(*out));
    return 0;
}

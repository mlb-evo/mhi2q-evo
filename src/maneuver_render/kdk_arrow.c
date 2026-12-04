#include "kdk_arrow.h"
#include <math.h>
#include <string.h>

#define CONTOUR_CAPACITY (2 * CR_KDK_MAX_PATH_POINTS + 3)
#define TRIANGLE_INDEX_CAPACITY (3 * (CONTOUR_CAPACITY - 2))
#define GEOMETRY_EPSILON 1e-7f
#define AREA_EPSILON 1e-10f

typedef struct {
    float x, z, distance, tx, tz;
} contour_point_t;
typedef struct {
    float x, y, z, distance;
} solid_point_t;

static float cross(float ax, float az, float bx, float bz) {
    return ax * bz - az * bx;
}

static float triangle_area(const contour_point_t *a, const contour_point_t *b,
                           const contour_point_t *c) {
    return cross(b->x - a->x, b->z - a->z, c->x - a->x, c->z - a->z);
}

static float signed_area(const contour_point_t *p, int count) {
    float area = 0;
    int i;
    for (i = 0; i < count; ++i) {
        const contour_point_t *a = &p[i], *b = &p[(i + 1) % count];
        area += cross(a->x, a->z, b->x, b->z);
    }
    return area * 0.5f;
}

static int direction(float x, float z, float *dx, float *dz) {
    float length = hypotf(x, z);
    if (!isfinite(length) || length <= GEOMETRY_EPSILON) {
        return 0;
    }
    *dx = x / length;
    *dz = z / length;
    return 1;
}

static int offset_vertex(const contour_point_t *p, int count, int index, float offset,
                         contour_point_t *out) {
    const contour_point_t *a = &p[(index + count - 1) % count];
    const contour_point_t *b = &p[index], *c = &p[(index + 1) % count];
    float ax, az, bx, bz;
    if (!direction(b->x - a->x, b->z - a->z, &ax, &az) ||
        !direction(c->x - b->x, c->z - b->z, &bx, &bz)) {
        return 0;
    }
    float divisor = 1 + ax * bx + az * bz;
    if (divisor <= GEOMETRY_EPSILON) {
        return 0;
    }
    *out = *b;
    out->x += offset * (-az - bz) / divisor;
    out->z += offset * (ax + bx) / divisor;
    out->distance += (out->x - b->x) * b->tx + (out->z - b->z) * b->tz;
    return isfinite(out->x) && isfinite(out->z);
}

static int segments_intersect(const contour_point_t *a, const contour_point_t *b,
                              const contour_point_t *c, const contour_point_t *d) {
    float denominator = cross(b->x - a->x, b->z - a->z, d->x - c->x, d->z - c->z);
    if (fabsf(denominator) <= AREA_EPSILON) {
        /* Parallel overlaps/touches are rejected by the on-edge checks below. */
        const contour_point_t *points[] = {a, b, c, d};
        int i;
        for (i = 0; i < 4; ++i) {
            const contour_point_t *p = points[i];
            const contour_point_t *u = i < 2 ? c : a, *v = i < 2 ? d : b;
            if (fabsf(triangle_area(u, v, p)) <= AREA_EPSILON &&
                p->x >= fminf(u->x, v->x) - GEOMETRY_EPSILON &&
                p->x <= fmaxf(u->x, v->x) + GEOMETRY_EPSILON &&
                p->z >= fminf(u->z, v->z) - GEOMETRY_EPSILON &&
                p->z <= fmaxf(u->z, v->z) + GEOMETRY_EPSILON) {
                return 1;
            }
        }
        return 0;
    }
    float t = cross(c->x - a->x, c->z - a->z, d->x - c->x, d->z - c->z) / denominator;
    float u = cross(c->x - a->x, c->z - a->z, b->x - a->x, b->z - a->z) / denominator;
    return t >= -GEOMETRY_EPSILON && t <= 1 + GEOMETRY_EPSILON && u >= -GEOMETRY_EPSILON &&
           u <= 1 + GEOMETRY_EPSILON;
}

static int simple_contour(const contour_point_t *p, int count) {
    int i, j;
    for (i = 0; i < count; ++i) {
        for (j = i + 1; j < count; ++j) {
            if (j == i + 1 || (i == 0 && j == count - 1)) {
                continue;
            }
            if (segments_intersect(&p[i], &p[(i + 1) % count], &p[j], &p[(j + 1) % count])) {
                return 0;
            }
        }
    }
    return 1;
}

static int triangulate(const contour_point_t *p, int count, int *triangles) {
    int active[CONTOUR_CAPACITY], remaining = count, written = 0, i;
    float sign = signed_area(p, count) > 0 ? 1 : -1;
    for (i = 0; i < count; ++i) {
        active[i] = i;
    }
    while (remaining > 2) {
        int found = 0;
        for (i = 0; i < remaining; ++i) {
            int a = active[(i + remaining - 1) % remaining], b = active[i];
            int c = active[(i + 1) % remaining], j, occupied = 0;
            if (sign * triangle_area(&p[a], &p[b], &p[c]) <= AREA_EPSILON) {
                continue;
            }
            for (j = 0; j < remaining; ++j) {
                int q = active[j];
                if (q != a && q != b && q != c &&
                    sign * triangle_area(&p[a], &p[b], &p[q]) >= -AREA_EPSILON &&
                    sign * triangle_area(&p[b], &p[c], &p[q]) >= -AREA_EPSILON &&
                    sign * triangle_area(&p[c], &p[a], &p[q]) >= -AREA_EPSILON) {
                    occupied = 1;
                    break;
                }
            }
            if (occupied) {
                continue;
            }
            triangles[written++] = a;
            triangles[written++] = b;
            triangles[written++] = c;
            memmove(active + i, active + i + 1, (remaining - i - 1) * sizeof(active[0]));
            --remaining;
            found = 1;
            break;
        }
        if (!found) {
            return 0;
        }
    }
    return written;
}

static int emit_triangle(route_mesh_t *m, solid_point_t a, solid_point_t b, solid_point_t c,
                         int reverse) {
    if (reverse) {
        solid_point_t swap = b;
        b = c;
        c = swap;
    }
    float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
    float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
    float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    float length = sqrtf(nx * nx + ny * ny + nz * nz);
    if (!isfinite(length) || length <= AREA_EPSILON || m->vert_count + 3 > RMESH_MAX_VERTS) {
        return 0;
    }
    solid_point_t vertices[] = {a, b, c};
    int i;
    for (i = 0; i < 3; ++i) {
        float *v = m->verts + m->vert_count * 6;
        v[0] = vertices[i].x;
        v[1] = vertices[i].y;
        v[2] = vertices[i].z;
        v[3] = nx / length;
        v[4] = ny / length;
        v[5] = nz / length;
        m->path_dist[m->vert_count++] = vertices[i].distance;
    }
    return 1;
}

static int emit_quad(route_mesh_t *m, solid_point_t a, solid_point_t b, solid_point_t c,
                     solid_point_t d, int reverse) {
    return emit_triangle(m, a, b, c, reverse) && emit_triangle(m, a, c, d, reverse);
}

int cr_kdk_arrow_build(const route_path_t *path, route_mesh_t *mesh) {
    route_path_t simplified;
    contour_point_t outer[CONTOUR_CAPACITY], inner[CONTOUR_CAPACITY];
    solid_point_t bottom[CONTOUR_CAPACITY], rim[CONTOUR_CAPACITY], top[CONTOUR_CAPACITY];
    int outer_triangles[TRIANGLE_INDEX_CAPACITY], inner_triangles[TRIANGLE_INDEX_CAPACITY];
    float tx[CR_KDK_MAX_PATH_POINTS], tz[CR_KDK_MAX_PATH_POINTS];
    int n, count = 0, i;
    if (!mesh) {
        return 0;
    }
    mesh->valid = mesh->vert_count = 0;
    if (!path || path->pt_count < 2 || path->pt_count > CR_KDK_MAX_PATH_POINTS ||
        !isfinite(path->dist[0]) || fabsf(path->dist[0]) > GEOMETRY_EPSILON) {
        return 0;
    }
    n = path->pt_count;
    for (i = 0; i < n; ++i) {
        if (!isfinite(path->px[i]) || !isfinite(path->py[i]) || !isfinite(path->dist[i]) ||
            (i && (path->dist[i] <= path->dist[i - 1] ||
                   hypotf(path->px[i] - path->px[i - 1], path->py[i] - path->py[i - 1]) <=
                       GEOMETRY_EPSILON))) {
            return 0;
        }
    }
    /* Remove redundant straight samples before insetting the end cap. Otherwise
     * a sample closer than the bevel radius can lie behind the inset cap. Keep
     * the original cumulative distances on every retained point. */
    simplified.pt_count = 0;
    for (i = 0; i < n; ++i) {
        if (i && i + 1 < n) {
            float ax, az, bx, bz;
            if (direction(path->px[i] - path->px[i - 1], path->py[i] - path->py[i - 1], &ax, &az) &&
                direction(path->px[i + 1] - path->px[i], path->py[i + 1] - path->py[i], &bx, &bz) &&
                fabsf(cross(ax, az, bx, bz)) <= GEOMETRY_EPSILON && ax * bx + az * bz > 0) {
                continue;
            }
        }
        int j = simplified.pt_count++;
        simplified.px[j] = path->px[i];
        simplified.py[j] = path->py[i];
        simplified.dist[j] = path->dist[i];
    }
    path = &simplified;
    n = path->pt_count;
    for (i = 0; i < n; ++i) {
        int before = i ? i - 1 : 0, after = i + 1 < n ? i + 1 : n - 1;
        if (!direction(path->px[after] - path->px[before], path->py[after] - path->py[before],
                       &tx[i], &tz[i])) {
            return 0;
        }
    }
    for (i = 0; i < n; ++i) {
        outer[count++] = (contour_point_t){path->px[i] - tz[i] * CR_KDK_SHAFT_WIDTH * 0.5f,
                                           path->py[i] + tx[i] * CR_KDK_SHAFT_WIDTH * 0.5f,
                                           path->dist[i], tx[i], tz[i]};
    }
    int last = n - 1;
    float x = path->px[last], z = path->py[last], end = path->dist[last];
    outer[count++] =
        (contour_point_t){x - tz[last] * CR_KDK_HEAD_WIDTH * 0.5f,
                          z + tx[last] * CR_KDK_HEAD_WIDTH * 0.5f, end, tx[last], tz[last]};
    outer[count++] =
        (contour_point_t){x + tx[last] * CR_KDK_HEAD_LENGTH, z + tz[last] * CR_KDK_HEAD_LENGTH,
                          end + CR_KDK_HEAD_LENGTH, tx[last], tz[last]};
    outer[count++] =
        (contour_point_t){x + tz[last] * CR_KDK_HEAD_WIDTH * 0.5f,
                          z - tx[last] * CR_KDK_HEAD_WIDTH * 0.5f, end, tx[last], tz[last]};
    for (i = last; i >= 0; --i) {
        outer[count++] = (contour_point_t){path->px[i] + tz[i] * CR_KDK_SHAFT_WIDTH * 0.5f,
                                           path->py[i] - tx[i] * CR_KDK_SHAFT_WIDTH * 0.5f,
                                           path->dist[i], tx[i], tz[i]};
    }
    float area = signed_area(outer, count);
    if (!isfinite(area) || fabsf(area) <= AREA_EPSILON || !simple_contour(outer, count)) {
        return 0;
    }
    for (i = 0; i < count; ++i) {
        if (!offset_vertex(outer, count, i, area > 0 ? CR_KDK_BEVEL_RADIUS : -CR_KDK_BEVEL_RADIUS,
                           &inner[i])) {
            return 0;
        }
        bottom[i] = (solid_point_t){outer[i].x, CR_KDK_BASE_HEIGHT, outer[i].z, outer[i].distance};
        rim[i] = (solid_point_t){outer[i].x,
                                 CR_KDK_BASE_HEIGHT + CR_KDK_BODY_HEIGHT - CR_KDK_BEVEL_RADIUS,
                                 outer[i].z, outer[i].distance};
        top[i] = (solid_point_t){inner[i].x, CR_KDK_BASE_HEIGHT + CR_KDK_BODY_HEIGHT, inner[i].z,
                                 fmaxf(0, fminf(end + CR_KDK_HEAD_LENGTH, inner[i].distance))};
    }
    if (area * signed_area(inner, count) <= 0 || !simple_contour(inner, count)) {
        return 0;
    }
    int lower_count = triangulate(outer, count, outer_triangles);
    int upper_count = triangulate(inner, count, inner_triangles);
    if (!lower_count || !upper_count) {
        return 0;
    }
    for (i = 0; i < count; ++i) {
        int next = (i + 1) % count;
        if (!emit_quad(mesh, bottom[i], bottom[next], rim[next], rim[i], area > 0) ||
            !emit_quad(mesh, rim[i], rim[next], top[next], top[i], area > 0)) {
            goto fail;
        }
    }
    for (i = 0; i < upper_count; i += 3) {
        if (!emit_triangle(mesh, top[inner_triangles[i]], top[inner_triangles[i + 1]],
                           top[inner_triangles[i + 2]], area > 0)) {
            goto fail;
        }
    }
    for (i = 0; i < lower_count; i += 3) {
        if (!emit_triangle(mesh, bottom[outer_triangles[i]], bottom[outer_triangles[i + 1]],
                           bottom[outer_triangles[i + 2]], area < 0)) {
            goto fail;
        }
    }
    mesh->valid = 1;
    return 1;
fail:
    mesh->vert_count = 0;
    return 0;
}

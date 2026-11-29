#include "renderer/raycast.h"

#include <math.h>
#include <string.h>
#include "common/mathutil.h"
#include "world/world.h"

/* Frame data and result buffers, global arrays of this file: the compiler then knows that writing
 * a pixel never changes the Frame being read, and keeps Frame values in registers across the loops. */
Frame g_fr;
uint32_t g_pix[PIX_H][PIX_W];
float g_depth[PIX_H][PIX_W];
uint16_t g_id[PIX_H][PIX_W];

/* beam segments and player bodies, copied once per frame before the worker threads start,
 * so the workers read a copy that cannot change under them */
#define MAXBODY 8
static Seg s_seg[MAXSEG];
static int s_nseg;
static Body s_body[MAXBODY];
static int s_nbody;
static float s_body_oy[MAXBODY];        /* ray origin height used for each body (camera y minus jump height) */
/* High beams are drawn by moving the ray origin down by LAYER_DY (once per frame), so the per-pixel
 * ray-to-beam math only ever deals with beams at height BEAM_Y */
static float s_seg_oy[MAXSEG];
static float s_segy[MAXSEG];            /* height of each beam: BEAM_Y or BEAM_Y + LAYER_DY */
static float s_glow[MAXOBJ][6];         /* portals and lit sensors tint their surroundings: x, z, strength, r, g, b */
static int s_nglow;
static const World *s_world;            /* the room being drawn (the View's, set once per frame) */

void raycast_prepare(const World *world, const Seg *seg, int nseg, const Body *body, int nbody, float cam_y)
{
    s_world = world;
    s_nseg = nseg < 0 ? 0 : nseg > MAXSEG ? MAXSEG : nseg;
    memcpy(s_seg, seg, sizeof *seg * (size_t)s_nseg);
    for (int i = 0; i < s_nseg; i++) {
        s_seg_oy[i] = s_seg[i].layer ? cam_y - LAYER_DY : cam_y;
        s_segy[i] = s_seg[i].layer ? BEAM_Y + LAYER_DY : BEAM_Y;
    }
    s_nbody = nbody < 0 ? 0 : nbody > MAXBODY ? MAXBODY : nbody;
    memcpy(s_body, body, sizeof *body * (size_t)s_nbody);
    /* a jumping body is tested by moving the ray origin down by its height, worked out here once per frame
     * instead of once per pixel */
    for (int i = 0; i < s_nbody; i++) s_body_oy[i] = s_body[i].y > 0 ? cam_y - s_body[i].y : cam_y;
    s_nglow = 0;
    for (int i = 0; i < s_world->nobj; i++) {
        const Obj *o = &s_world->obj[i];
        if (o->held || !(o->kind == O_PORTAL || (o->kind == O_SENSOR && o->lit))) continue;
        float k = o->kind == O_PORTAL ? 0.3f : 0.6f;
        float *gl = s_glow[s_nglow++];
        gl[0] = (float)o->x + 0.5f; gl[1] = (float)o->z + 0.5f; gl[2] = k;
        gl[3] = o->col[0]; gl[4] = o->col[1]; gl[5] = o->col[2];
    }
}

/* fraction of the band [a, b] covered by the span [e - fw/2, e + fw/2] one pixel covers.
 * Paints thin lines to the pixel size (fw): a line thinner than a pixel fades instead of breaking up */
static inline float band(float e, float a, float b, float fw)
{
    float h = fmaxf(fw * 0.5f, 1e-4f), lo = fmaxf(e - h, a), hi = fminf(e + h, b);
    return clampf((hi - lo) / (2 * h), 0, 1);
}

static inline float mixf(float a, float b, float k) { return a + (b - a) * k; }

/* colour per player: body, head (player 0 keeps the original colours) */
static const float BODY_COL[2][2][3] = {
    { { 0.26f, 0.22f, 0.36f }, { 0.85f, 0.42f, 0.17f } },
    { { 0.18f, 0.34f, 0.30f }, { 0.95f, 0.78f, 0.30f } },
};
/* hint guide: pale glowing cyan */
static const float GUIDE_COL[2][3] = { { 0.55f, 1.00f, 1.05f }, { 0.95f, 1.05f, 1.10f } };

/* ---------- screen ray tracing ---------- */

typedef struct { float r, g, b, T; } Acc;
static inline void layer(Acc *a, float r, float g, float b, float alpha)
{
    float k = a->T * alpha;
    a->r += k * r; a->g += k * g; a->b += k * b;
    a->T *= 1 - alpha;
}

static inline float sd_box(float x, float y, float z, float hx, float hy, float hz)
{
    float qx = fabsf(x) - hx, qy = fabsf(y) - hy, qz = fabsf(z) - hz;
    float ox = fmaxf(qx, 0), oy = fmaxf(qy, 0), oz = fmaxf(qz, 0);
    return sqrtf(ox * ox + oy * oy + oz * oz) + fminf(fmaxf(qx, fmaxf(qy, qz)), 0);
}

/* object shapes in coordinates (x, y, z) from the cell centre at floor level; material number in mat.
 * Readable from above: every object sits on a round base (a colour ring by kind on top),
 * and mirror panels are thick with a bright top, so from above a mirror's direction shows as a bright bar */
enum {
    M_BASE, M_SILVER, M_FRAME, M_GLASSY, M_PRISM, M_FILTER, M_BODY,
    M_NOZZLE, M_GEM, M_EYE, M_RING, M_CORE, M_CRATE, M_LIFT,
};

#define BASE_R 0.42f                    /* base radius */
#define BASE_H 0.10f                    /* base height */

static float obj_sdf(const Obj *o, float x, float y, float z, int *mat)
{
    float d = fmaxf(sqrtf(x * x + z * z) - BASE_R, fabsf(y - BASE_H / 2) - BASE_H / 2), e;
    *mat = M_BASE;
    switch (o->kind) {
    case O_MIRROR:
    case O_SPLIT: {
        float a = (float)o->rot * PI / 8, c = cosf(a), s = sinf(a);
        float u = x * c + z * s, w = -x * s + z * c;
        e = sd_box(u, y - 0.56f, w, 0.40f, 0.33f, 0.065f);       /* mirror panel: copper only on the two side posts */
        if (e < d) { d = e; *mat = fabsf(u) > 0.35f ? M_FRAME : o->kind == O_MIRROR ? M_SILVER : M_GLASSY; }
        e = sd_box(u, y - 0.17f, w, 0.05f, 0.08f, 0.05f);         /* post between base and panel */
        if (e < d) { d = e; *mat = M_FRAME; }
        break;
    }
    case O_PRISM: {                                               /* triangular prism (inner radius 0.22) */
        float t = -1e9f;
        for (int k = 0; k < 3; k++) {
            float a = PI / 2 + (float)k * 2 * PI / 3;
            t = fmaxf(t, x * cosf(a) + z * sinf(a) - 0.22f);
        }
        e = fmaxf(t, fabsf(y - 0.46f) - 0.36f);
        if (e < d) { d = e; *mat = M_PRISM; }
        break;
    }
    case O_FILTER:
        /* coloured glass box: filters light from any direction (same shape as in optics).
         * Corner posts and the top and bottom bands are the frame */
        e = sd_box(x, y - 0.50f, z, 0.28f, 0.32f, 0.28f);
        if (e < d) {
            int corner_post = fabsf(x) > 0.23f && fabsf(z) > 0.23f, band = fabsf(y - 0.50f) > 0.27f;
            d = e;
            *mat = corner_post || band ? M_FRAME : M_FILTER;
        }
        break;
    case O_EMIT:
        /* emitter not facing east: turn it toward where it shoots (45 degree steps) */
        if (o->rot) {
            float a = (float)o->rot * PI / 4, c = cosf(a), s = sinf(a), u = x * c + z * s, w = -x * s + z * c;
            x = u; z = w;
        }
        e = sd_box(x + 0.04f, y - 0.42f, z, 0.25f, 0.24f, 0.24f);
        if (e < d) { d = e; *mat = M_BODY; }
        e = sd_box(x - 0.29f, y - 0.55f, z, 0.07f, 0.07f, 0.07f);
        if (e < d) { d = e; *mat = M_NOZZLE; }
        break;
    case O_CRYSTAL:
        e = (fabsf(x) + fabsf(y - 0.60f) * 0.7f + fabsf(z) - 0.38f) * 0.57f;
        if (e < d) { d = e; *mat = M_GEM; }
        break;
    /* sensor: a round lens on a short post (covers the beam height) */
    case O_SENSOR:
        e = fmaxf(sqrtf(x * x + z * z) - 0.17f, fabsf(y - 0.23f) - 0.13f);
        if (e < d) { d = e; *mat = M_BODY; }
        e = sqrtf(x * x + (y - 0.50f) * (y - 0.50f) + z * z) - 0.19f;
        if (e < d) { d = e; *mat = M_EYE; }
        break;
    /* portal: a horizontal ring, a slowly turning vertical ring and a glowing core */
    case O_PORTAL: {
        float yy = y - 0.55f;
        float a = (float)g_fr.frame * 0.06f, c = cosf(a), s = sinf(a);   /* the vertical ring turns with time */
        float u = x * c + z * s, w = -x * s + z * c;
        float q = sqrtf(x * x + z * z) - 0.27f;
        e = sqrtf(q * q + yy * yy) - 0.045f;
        if (e < d) { d = e; *mat = M_RING; }
        q = sqrtf(u * u + yy * yy) - 0.27f;
        e = sqrtf(q * q + w * w) - 0.035f;
        if (e < d) { d = e; *mat = M_RING; }
        e = sqrtf(x * x + yy * yy + z * z) - 0.11f;
        if (e < d) { d = e; *mat = M_CORE; }
        e = fmaxf(sqrtf(x * x + z * z) - 0.035f, fabsf(y - 0.20f) - 0.12f);
        if (e < d) { d = e; *mat = M_FRAME; }
        break;
    }
    /* light lift: a glass tube spanning both beam heights, a ring at each */
    case O_LIFT: {
        float r = sqrtf(x * x + z * z), q = r - 0.19f;   /* distance from the axis, and from a ring's centre line */
        float y1 = y - (BEAM_Y - 1), y2 = y - (BEAM_Y - 1 + LAYER_DY);   /* height above each beam's ring */
        e = fmaxf(r - 0.14f, fabsf(y - 1.05f) - 0.64f);
        if (e < d) { d = e; *mat = M_LIFT; }
        e = fminf(sqrtf(q * q + y1 * y1), sqrtf(q * q + y2 * y2)) - 0.045f;
        if (e < d) { d = e; *mat = M_FRAME; }
        e = fmaxf(r - 0.06f, fabsf(y - 0.26f) - 0.16f);   /* post on the base */
        if (e < d) { d = e; *mat = M_FRAME; }
        break;
    }
    /* box: a wooden crate with copper bands on the edges (same size as BOX_HALF in optics) */
    case O_BOX:
        e = sd_box(x, y - 0.42f, z, 0.30f, 0.32f, 0.30f);
        if (e < d) {
            d = e;
            *mat = (fabsf(x) > 0.25f) + (fabsf(z) > 0.25f) + (fabsf(y - 0.42f) > 0.27f) >= 2 ? M_FRAME : M_CRATE;
        }
        break;
    }
    return d;
}

/* light at one surface point: soft light from above + colour near beams + lit crystals */
static void surface_light(float px, float py, float pz, float nx, float ny, float nz, float *lr, float *lg, float *lb)
{
    /* bright base light so shapes and colours read without beams,
     * and beams/crystals tint only a small area so they do not wash objects out */
    float ndl = fmaxf(0, nx * 0.35f + ny * 0.85f + nz * 0.4f);
    float base = 0.34f + 0.50f * ndl;
    *lr = base; *lg = base; *lb = base * 1.06f;
    for (int i = 0; i < s_nseg; i++) {
        const Seg *s = &s_seg[i];
        float ex = s->x1 - s->x0, ez = s->z1 - s->z0, l2 = ex * ex + ez * ez;
        float t = l2 > 0 ? clampf(((px - s->x0) * ex + (pz - s->z0) * ez) / l2, 0, 1) : 0;
        float dx = px - (s->x0 + ex * t), dy = py - s_segy[i], dz = pz - (s->z0 + ez * t);
        float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > 2) continue;
        float f = 1 / (1 + d2 / 0.08f);
        f *= f * 0.9f;
        *lr += s->r * f; *lg += s->g * f; *lb += s->b * f;
    }
    for (int i = 0; i < s_world->nobj; i++) {
        const Obj *o = &s_world->obj[i];
        if (o->kind != O_CRYSTAL && o->kind != O_EMIT) continue;
        float k = o->kind == O_EMIT ? 0.35f : o->lit ? 1.1f : 0.08f;
        float dx = px - ((float)o->x + 0.5f), dy = py - 1.6f, dz = pz - ((float)o->z + 0.5f);
        float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > 4) continue;
        float f = k / (1 + d2 / 0.3f);
        f *= f;
        *lr += o->col[0] * f; *lg += o->col[1] * f; *lb += o->col[2] * f;
    }
    for (int i = 0; i < s_nglow; i++) {                   /* lit sensors, portals */
        const float *gl = s_glow[i];
        float dx = px - gl[0], dy = py - 1.55f, dz = pz - gl[1];
        float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > 4) continue;
        float f = gl[2] / (1 + d2 / 0.3f);
        f *= f;
        *lr += gl[3] * f; *lg += gl[4] * f; *lb += gl[5] * f;
    }
}

/* light trace on the floor: beams float BEAM_Y - 1 above the floor, so seen obliquely they seem off their cells.
 * A thin line on the floor right under each beam shows the cells it really crosses */
static void floor_trace(float px, float pz, float fw, float *lr, float *lg, float *lb)
{
    /* never thinner than a pixel; fainter as it widens */
    float w = fmaxf(0.05f, 0.6f * fw), lim = 9 * w * w, kw = 0.05f / w;
    for (int i = 0; i < s_nseg; i++) {
        const Seg *s = &s_seg[i];
        float ex = s->x1 - s->x0, ez = s->z1 - s->z0, l2 = ex * ex + ez * ez;
        float t = l2 > 0 ? clampf(((px - s->x0) * ex + (pz - s->z0) * ez) / l2, 0, 1) : 0;
        float dx = px - (s->x0 + ex * t), dz = pz - (s->z0 + ez * t), d2 = dx * dx + dz * dz;
        if (d2 > lim) continue;
        float f = 0.55f * kw * expf(-d2 / (w * w));
        *lr += s->r * f; *lg += s->g * f; *lb += s->b * f;
    }
}

/* ---------- ambient occlusion and contact shadows ---------- */

/* blocks at body height that darken the floor next to them */
static inline int ao_solid(int x, int z)
{
    if ((unsigned)x >= ROOM_W || (unsigned)z >= ROOM_D) return 1;
    int b = s_world->blk[1][z][x];
    return b == B_WALL || b == B_DOOR || b == B_GATE;
}

/* falloff from an occluding edge: 1 at the edge, 0 at distance r */
static inline float ao_fall(float d, float r)
{
    float k = 1 - d / r;
    return k > 0 ? k * k : 0;
}

/* How much the floor point (hx, hz) in cell (x, z) is occluded, 0..1:
 * walls on the four sides and inner corners, plus soft contact shadows
 * under objects and player bodies. Only reads the voxel grid and lists. */
static float floor_occlusion(float hx, float hz, int x, int z)
{
    const float R = 0.5f;
    float u = hx - (float)x, v = hz - (float)z, occ = 0;
    int l = ao_solid(x - 1, z), r = ao_solid(x + 1, z), n = ao_solid(x, z - 1), s = ao_solid(x, z + 1);
    if (l) occ += ao_fall(u, R);
    if (r) occ += ao_fall(1 - u, R);
    if (n) occ += ao_fall(v, R);
    if (s) occ += ao_fall(1 - v, R);
    if (!l && !n && ao_solid(x - 1, z - 1)) occ += ao_fall(sqrtf(u * u + v * v), R);
    if (!r && !n && ao_solid(x + 1, z - 1)) occ += ao_fall(sqrtf((1 - u) * (1 - u) + v * v), R);
    if (!l && !s && ao_solid(x - 1, z + 1)) occ += ao_fall(sqrtf(u * u + (1 - v) * (1 - v)), R);
    if (!r && !s && ao_solid(x + 1, z + 1)) occ += ao_fall(sqrtf((1 - u) * (1 - u) + (1 - v) * (1 - v)), R);
    for (int dz = -1; dz <= 1; dz++)                         /* objects stand on a base of radius ~0.4 */
        for (int dx = -1; dx <= 1; dx++) {
            int ox = x + dx, oz = z + dz;
            if ((unsigned)ox >= ROOM_W || (unsigned)oz >= ROOM_D || !s_world->objat[oz][ox]) continue;
            float ex = hx - ((float)ox + 0.5f), ez = hz - ((float)oz + 0.5f);
            occ += 0.7f * ao_fall(fmaxf(sqrtf(ex * ex + ez * ez) - 0.3f, 0), 0.32f);
        }
    for (int i = 0; i < s_nbody; i++) {                      /* player bodies, radius 0.2 */
        float ex = hx - s_body[i].x, ez = hz - s_body[i].z;
        float sh = 0.6f * ao_fall(fmaxf(sqrtf(ex * ex + ez * ez) - 0.12f, 0), 0.3f);
        if (s_body[i].y > 0) sh *= fmaxf(0, 1 - s_body[i].y * 1.2f);   /* shadow fades while jumping */
        occ += sh;
    }
    return fminf(occ, 1);
}

#define BODY_R 0.2f                     /* drawn body: a cylinder from the floor top (y 1) to y 2 */
#define BODY_TOP 2.0f
#define HEAD_R 0.17f                    /* and a head sphere above it */
#define HEAD_Y 2.17f

static void set_normal(float *nx, float *ny, float *nz, float x, float y, float z)
{
    *nx = x;
    *ny = y;
    *nz = z;
}

/*
 * Where a screen ray from (ox, oy, oz) in direction (dx, dy, dz) first hits a player body:
 * the side of the cylinder, its flat top, or the head. Returns the distance (1e9: misses) and sets
 * the surface normal and whether it hit the head.
 */
static float player_hit(const Body *pb, float ox, float oy, float oz, float dx, float dy, float dz,
                        float *nx, float *ny, float *nz, int *head)
{
    float best = 1e9f;
    float fx = ox - pb->x, fz = oz - pb->z;              /* ray origin relative to the body's axis */

    float a = dx * dx + dz * dz;                          /* side: solve |(f + d t) in xz| = BODY_R */
    float b = fx * dx + fz * dz;
    float c = fx * fx + fz * fz - BODY_R * BODY_R;
    float disc = b * b - a * c;
    if (a > 1e-8f && disc > 0) {
        float t = (-b - sqrtf(disc)) / a, y = oy + dy * t;
        if (t > 0 && y >= 1.0f && y <= BODY_TOP) {
            best = t;
            set_normal(nx, ny, nz, (fx + dx * t) / BODY_R, 0, (fz + dz * t) / BODY_R);
            *head = 0;
        }
    }

    if (dy < 0) {                                         /* the flat top, seen from above */
        float t = (BODY_TOP - oy) / dy, qx = fx + dx * t, qz = fz + dz * t;
        if (t > 0 && t < best && qx * qx + qz * qz < BODY_R * BODY_R) {
            best = t;
            set_normal(nx, ny, nz, 0, 1, 0);
            *head = 0;
        }
    }

    float hx = fx, hy = oy - HEAD_Y, hz = fz;             /* head: a sphere */
    float hb = hx * dx + hy * dy + hz * dz;
    float hc = hx * hx + hy * hy + hz * hz - HEAD_R * HEAD_R;
    float hdisc = hb * hb - hc;
    if (hdisc > 0) {
        float t = -hb - sqrtf(hdisc);
        if (t > 0 && t < best) {
            best = t;
            set_normal(nx, ny, nz, (hx + dx * t) / HEAD_R, (hy + dy * t) / HEAD_R, (hz + dz * t) / HEAD_R);
            *head = 1;
        }
    }
    return best;
}

static int near_wall(const Frame *F, int x, int z)
{
    if (x != 0 && z != 0 && x != ROOM_W - 1 && z != ROOM_D - 1) return 0;
    float cx = (float)x + 0.5f - ROOM_W / 2.0f, cz = (float)z + 0.5f - ROOM_D / 2.0f;
    return cx * F->nearx + cz * F->nearz > 2.0f;
}

/* closest distance between a screen ray and a beam segment; *tc gets the distance along the ray to that point */
static float ray_seg_dist(float ox, float oy, float oz, float dx, float dy, float dz, float tmax,
                          const Seg *s, float *tc)
{
    float ax = s->x0, ay = BEAM_Y, az = s->z0, ex = s->x1 - s->x0, ez = s->z1 - s->z0;
    float rx = ox - ax, ry = oy - ay, rz = oz - az;
    float a = dx * dx + dy * dy + dz * dz, e = ex * ex + ez * ez, f = ex * rx + ez * rz;
    float c = dx * rx + dy * ry + dz * rz, b = dx * ex + dz * ez, den = a * e - b * b;
    float t = den > 1e-8f ? clampf((b * f - c * e) / den, 0, tmax) : 0;
    float u = e > 1e-8f ? clampf((b * t + f) / e, 0, 1) : 0;
    t = clampf((b * u - c) / a, 0, tmax);
    float qx = ox + dx * t - (ax + ex * u), qy = oy + dy * t - ay, qz = oz + dz * t - (az + ez * u);
    *tc = t;
    return sqrtf(qx * qx + qy * qy + qz * qz);
}

/*
 * ---------- one screen ray ----------
 *
 * trace() follows one ray from the camera:
 *   1. march()       walks the voxel grid cell by cell (3D DDA) until something opaque:
 *                    a player body, a block face (floor, wall, door, plate, gate, hatch) or an object.
 *                    Glass blocks on the way only add a faint layer.
 *   2. add_background()  the dark outside behind whatever was see-through, and a distance haze in first person
 *   3. add_beams()   the light beams glow on top, brighter the closer they pass the ray
 * Colours pile up front to back in an Acc (layer()).
 */

typedef struct { float ox, oy, oz, dx, dy, dz; } Ray;   /* origin and unit direction */
typedef struct { float r, g, b; } Rgb;

#define NO_HIT 1e9f

static inline float dot_view(const Frame *F, const Ray *r) { return r->dx * F->fx + r->dy * F->fy + r->dz * F->fz; }

/* where the ray is inside the room box: from *t0 to *t1 (nothing when *t1 <= *t0) */
static void room_span(const Ray *r, float *t0, float *t1)
{
    float o[3] = { r->ox, r->oy, r->oz }, d[3] = { r->dx, r->dy, r->dz }, size[3] = { ROOM_W, ROOM_H, ROOM_D };
    *t0 = 0;
    *t1 = NO_HIT;
    for (int k = 0; k < 3; k++) {
        if (fabsf(d[k]) < 1e-8f) {                        /* parallel to these two faces */
            if (o[k] < 0 || o[k] > size[k]) *t1 = -1;
            continue;
        }
        float a = (0 - o[k]) / d[k], b = (size[k] - o[k]) / d[k];
        if (a > b) {
            float tmp = a;
            a = b;
            b = tmp;
        }
        *t0 = fmaxf(*t0, a);
        *t1 = fminf(*t1, b);
    }
}

/* ---------- player bodies ---------- */

typedef struct {
    float t;                            /* distance along the ray (NO_HIT: none) */
    float nx, ny, nz;                   /* surface normal */
    int head;                           /* 1: the head sphere, 0: the body */
    int who;                            /* Body.who */
} BodyHit;

static BodyHit nearest_body(const Ray *r)
{
    BodyHit best = { NO_HIT, 0, 0, 0, 0, 0 };
    for (int i = 0; i < s_nbody; i++) {
        BodyHit h = { 0, 0, 0, 0, 0, s_body[i].who };
        h.t = player_hit(&s_body[i], r->ox, s_body_oy[i], r->oz, r->dx, r->dy, r->dz, &h.nx, &h.ny, &h.nz, &h.head);
        if (i == 0 || h.t < best.t) best = h;
    }
    return best;
}

static void shade_body(const Ray *r, const BodyHit *b, Acc *acc)
{
    float hx = r->ox + r->dx * b->t, hy = r->oy + r->dy * b->t, hz = r->oz + r->dz * b->t, lr, lg, lb;
    surface_light(hx + b->nx * 0.02f, hy + b->ny * 0.02f, hz + b->nz * 0.02f, b->nx, b->ny, b->nz, &lr, &lg, &lb);
    /* the hint guide glows on its own, brighter toward the silhouette */
    if (b->who == BODY_GUIDE) {
        const float *col = GUIDE_COL[b->head];
        float rim = 1 - fabsf(b->nx * r->dx + b->ny * r->dy + b->nz * r->dz);
        float r = col[0] * lr * 150 + 50 + 120 * rim;
        float g = col[1] * lg * 150 + 120 + 110 * rim;
        float bl = col[2] * lb * 150 + 130 + 110 * rim;
        layer(acc, r, g, bl, 1);
    } else {
        const float *col = BODY_COL[b->who & 1][b->head];
        layer(acc, col[0] * lr * 255, col[1] * lg * 255, col[2] * lb * 255, 1);
    }
}

/* ---------- walking the voxel grid (3D DDA) ---------- */

typedef struct {
    int x, y, z;                        /* current cell */
    int sx, sy, sz;                     /* step per axis: +1 or -1 */
    float tmx, tmy, tmz;                /* distance along the ray to the next cell boundary on each axis */
    float tdx, tdy, tdz;                /* distance between two boundaries on each axis */
    float tcell;                        /* where the ray entered the current cell */
    int axis;                           /* axis of the face it entered through (-1: at the room boundary) */
} Walk;

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* distance between cell boundaries for direction component d (never divides by zero) */
static inline float boundary_step(float d) { return fabsf(1 / (fabsf(d) > 1e-8f ? d : 1e-8f)); }

static void walk_start(Walk *w, const Ray *r, float t0)
{
    float px = r->ox + r->dx * (t0 + 1e-4f), py = r->oy + r->dy * (t0 + 1e-4f), pz = r->oz + r->dz * (t0 + 1e-4f);
    w->x = clampi((int)floorf(px), 0, ROOM_W - 1);
    w->y = clampi((int)floorf(py), 0, ROOM_H - 1);
    w->z = clampi((int)floorf(pz), 0, ROOM_D - 1);
    w->sx = r->dx > 0 ? 1 : -1;
    w->sy = r->dy > 0 ? 1 : -1;
    w->sz = r->dz > 0 ? 1 : -1;
    w->tdx = boundary_step(r->dx);
    w->tdy = boundary_step(r->dy);
    w->tdz = boundary_step(r->dz);
    w->tmx = t0 + (r->dx > 0 ? (float)w->x + 1 - px : px - (float)w->x) * w->tdx;
    w->tmy = t0 + (r->dy > 0 ? (float)w->y + 1 - py : py - (float)w->y) * w->tdy;
    w->tmz = t0 + (r->dz > 0 ? (float)w->z + 1 - pz : pz - (float)w->z) * w->tdz;
    w->tcell = t0;
    w->axis = -1;
}

/* where the ray leaves the current cell */
static inline float walk_exit(const Walk *w) { return fminf(w->tmx, fminf(w->tmy, w->tmz)); }

/* step into the next cell; 0 when that is outside the room */
static int walk_next(Walk *w)
{
    w->tcell = walk_exit(w);
    if (w->tmx <= w->tmy && w->tmx <= w->tmz) { w->x += w->sx; w->tmx += w->tdx; w->axis = 0; }
    else if (w->tmy <= w->tmz) { w->y += w->sy; w->tmy += w->tdy; w->axis = 1; }
    else { w->z += w->sz; w->tmz += w->tdz; w->axis = 2; }
    return (unsigned)w->x < ROOM_W && (unsigned)w->y < ROOM_H && (unsigned)w->z < ROOM_D;
}

/* ---------- block faces ---------- */

/* the block as the camera sees it: in top-down view walls on the camera side are cut away to see inside */
static int visible_block(const Frame *F, const Walk *w)
{
    int b = s_world->blk[w->y][w->z][w->x];
    if (b == B_WALL && w->y >= 2 && !F->fp && near_wall(F, w->x, w->z)) return B_AIR;
    return b;
}

static inline int is_opaque(int b) { return b == B_FLOOR || b == B_WALL || b == B_DOOR || b >= B_PLATE; }

typedef struct {
    float hx, hy, hz;                   /* hit point */
    float nx, ny, nz;                   /* face normal */
    float u, v;                         /* position on the face, 0..1 */
    float edge;                         /* distance to the nearest edge of the face */
    float fws;                          /* length one pixel covers on the surface here (longer at grazing angles) */
    int axis;                           /* 0 x, 1 y, 2 z */
} Face;

static Face block_face(const Frame *F, const Ray *r, const Walk *w)
{
    Face f;
    float t = w->tcell;
    f.hx = r->ox + r->dx * t;
    f.hy = r->oy + r->dy * t;
    f.hz = r->oz + r->dz * t;
    f.axis = w->axis;
    if (f.axis < 0) {                                     /* hit right at the room boundary: use the nearest face */
        float fx = f.hx - floorf(f.hx), fy = f.hy - floorf(f.hy), fz = f.hz - floorf(f.hz);
        float m = fminf(fminf(fminf(fx, 1 - fx), fminf(fy, 1 - fy)), fminf(fz, 1 - fz));
        f.axis = (m == fx || m == 1 - fx) ? 0 : (m == fy || m == 1 - fy) ? 1 : 2;
    }
    f.nx = f.axis == 0 ? (float)-w->sx : 0;
    f.ny = f.axis == 1 ? (float)-w->sy : 0;
    f.nz = f.axis == 2 ? (float)-w->sz : 0;
    f.u = f.axis == 0 ? f.hz - floorf(f.hz) : f.hx - floorf(f.hx);
    f.v = f.axis == 1 ? f.hz - floorf(f.hz) : f.hy - floorf(f.hy);
    f.fws = t * F->pix / fmaxf(fabsf(r->dx * f.nx + r->dy * f.ny + r->dz * f.nz), 0.2f);
    f.edge = fminf(fminf(f.u, 1 - f.u), fminf(f.v, 1 - f.v));
    return f;
}

static inline Rgb rgb(float r, float g, float b) { return (Rgb){ r, g, b }; }
static inline Rgb rgb_mix(Rgb a, Rgb b, float k)
{
    return rgb(mixf(a.r, b.r, k), mixf(a.g, b.g, k), mixf(a.b, b.b, k));
}
static inline Rgb rgb_scale(Rgb a, float k) { return rgb(a.r * k, a.g * k, a.b * k); }

/* floor tiles: a checkerboard with thin border lines */
static Rgb floor_colour(const Walk *w, const Face *f)
{
    float k = ((w->x + w->z) & 1) ? 1.0f : 0.86f;
    k *= 1 - 0.4f * band(f->edge, -0.04f, 0.04f, f->fws);
    return rgb(0.26f * k, 0.27f * k, 0.32f * k);
}

/* door: wood with a light cross */
static Rgb door_colour(const Face *f)
{
    float c = band(fminf(fabsf(f->u - 0.5f), fabsf(f->v - 0.5f)), -0.04f, 0.04f, f->fws);
    return rgb(mixf(0.42f, 0.9f, c), mixf(0.30f, 0.75f, c), mixf(0.18f, 0.35f, c));
}

/* plate: copper, green when pressed; with a link number the plate and its rim take the link colour */
static Rgb plate_colour(int b, int link, const Face *f)
{
    float rim = f->axis != 1 ? 1 : band(f->edge, -0.12f, 0.12f, f->fws);
    Rgb c = b == B_PLATE_ON ? rgb(0.30f, 0.95f, 0.45f) : rgb(0.80f, 0.52f, 0.24f);
    if (!link) return rgb_mix(c, rgb(0.22f, 0.22f, 0.27f), rim);
    const float *lc = CHAN_COL[link];
    if (b == B_PLATE) c = rgb(lc[0] * 0.85f, lc[1] * 0.85f, lc[2] * 0.85f);
    return rgb_mix(c, rgb(lc[0] * 0.45f, lc[1] * 0.45f, lc[2] * 0.45f), rim);
}

/* gate: vertical bars with a band across the middle, in the link colour if it has one */
static Rgb gate_colour(int link, const Face *f)
{
    const float *lc = CHAN_COL[link];
    Rgb c = link ? rgb(lc[0] * 0.6f, lc[1] * 0.6f, lc[2] * 0.6f) : rgb(0.34f, 0.50f, 0.66f);
    if (f->ny != 0) return c;                             /* top and bottom: plain */
    float s = fmodf(f->u * 4 + 0.25f, 1);
    float bar = band(fminf(fabsf(s - 0.25f), fminf(fabsf(s - 1.25f), fabsf(s + 0.75f))) / 4, -0.0625f, 0.0625f, f->fws);
    c = rgb_mix(c, rgb(0.12f, 0.17f, 0.24f), bar);
    float across = band(fabsf(f->v - 0.5f), -0.05f, 0.05f, f->fws);
    Rgb band_col = link ? rgb(CHAN_COL[link][0], CHAN_COL[link][1], CHAN_COL[link][2]) : rgb(0.55f, 0.72f, 0.90f);
    return rgb_mix(c, band_col, across);
}

/* hatch: a wooden board with a yellow striped rim */
static Rgb hatch_colour(const Face *f)
{
    float rim = f->axis != 1 ? 1 : band(f->edge, -0.10f, 0.10f, f->fws);
    float stripe = band(fmodf(f->hx + f->hz + 8, 0.5f), 0, 0.25f, f->fws);
    Rgb rim_col = rgb_mix(rgb(0.20f, 0.18f, 0.15f), rgb(0.95f, 0.78f, 0.20f), stripe);
    return rgb_mix(rgb(0.55f, 0.38f, 0.22f), rim_col, rim);
}

/* wall: bricks 0.5 cell wide and half a cell high, rows offset by half a brick, darker at the foot */
static Rgb wall_colour(const Walk *w, const Face *f)
{
    float k = f->ny > 0 ? 1.15f : 1.0f;
    if (f->ny == 0) {
        float vv = f->hy - floorf(f->hy), row = floorf(f->hy * 2);
        float uu = (f->axis == 0 ? f->hz : f->hx) + ((int)row % 2) * 0.5f;
        float e1 = fmodf(vv * 2, 1) * 0.5f, e2 = fmodf(uu, 1);
        float joint = fmaxf(band(e1, 0, 0.035f, f->fws) + band(e1, 0.5f, 0.535f, f->fws),
                            band(e2, 0, 0.04f, f->fws) + band(e2, 1, 1.04f, f->fws));
        k *= 1 - 0.3f * fminf(joint, 1);
        if (w->y == 1) k *= 1 - 0.35f * ao_fall(f->hy - 1, 0.45f);
    }
    return rgb(0.33f * k, 0.33f * k, 0.40f * k);
}

static Rgb block_colour(int b, const Walk *w, const Face *f)
{
    int link = s_world->chan[w->z][w->x];
    switch (b) {
    case B_FLOOR: return floor_colour(w, f);
    case B_DOOR: return door_colour(f);
    case B_PLATE:
    case B_PLATE_ON: return plate_colour(b, link, f);
    case B_GATE: return gate_colour(link, f);
    case B_HATCH: return hatch_colour(f);
    default: return wall_colour(w, f);
    }
}

/* light a block face and add it; returns the face's id for the outline pass */
static uint16_t shade_block(const Frame *F, const Ray *r, const Walk *w, int b, Acc *acc)
{
    Face f = block_face(F, r, w);
    Rgb c = block_colour(b, w, &f);
    int top = f.axis == 1 && f.ny > 0;
    /* ambient occlusion */
    if (w->y == 0 && top) c = rgb_scale(c, 1 - 0.5f * floor_occlusion(f.hx, f.hz, w->x, w->z));

    /* yellow rim on the marked cell (game: place here, editor: cursor): floors from either side, other blocks on top */
    float rim = 0;
    int marked = w->x == F->tx && w->z == F->tz && f.axis == 1;
    int floorlike = b == B_FLOOR || b == B_PLATE || b == B_PLATE_ON || b == B_HATCH;
    if (marked && (floorlike || f.ny > 0)) rim = band(f.edge, 0, 0.09f, f.fws);

    float lr, lg, lb;
    surface_light(f.hx + f.nx * 0.01f, f.hy + f.ny * 0.01f, f.hz + f.nz * 0.01f, f.nx, f.ny, f.nz, &lr, &lg, &lb);
    if (w->y == 0 && top) floor_trace(f.hx, f.hz, f.fws, &lr, &lg, &lb);   /* the floor right under a beam */
    layer(acc, mixf(c.r * lr * 255, 255, rim), mixf(c.g * lg * 255, 205, rim), mixf(c.b * lb * 255, 80, rim), 1);
    return (uint16_t)(b * 8 + f.axis * 2 + (f.nx + f.ny + f.nz > 0) + 1);
}

/* glass block: faintly see-through, with bright edges */
static void shade_glass(const Frame *F, const Ray *r, float t, Acc *acc)
{
    float hx = r->ox + r->dx * t, hy = r->oy + r->dy * t, hz = r->oz + r->dz * t;
    float fw = t * F->pix;                                /* one pixel's width at this distance */
    float fx = hx - floorf(hx), fy = hy - floorf(hy), fz = hz - floorf(hz);
    float c0 = band(fminf(fx, 1 - fx), -0.05f, 0.05f, fw);
    float c1 = band(fminf(fy, 1 - fy), -0.05f, 0.05f, fw);
    float c2 = band(fminf(fz, 1 - fz), -0.05f, 0.05f, fw);
    /* the hit face's own axis is always near 1: the middle one of the three says how close to an edge */
    float e = c0 + c1 + c2 - fmaxf(c0, fmaxf(c1, c2)) - fminf(c0, fminf(c1, c2));
    layer(acc, mixf(120, 190, e), mixf(190, 235, e), mixf(230, 255, e), mixf(0.14f, 0.55f, e));
}

/* ---------- objects ---------- */

/* the object to sphere-trace in this cell: objects stand in row 1, a lift also reaches row 2 */
static const Obj *object_in_cell(int x, int y, int z)
{
    int oi = s_world->objat[z][x];
    if (!oi) return NULL;
    const Obj *o = &s_world->obj[oi - 1];
    return y == 1 || (y == 2 && o->kind == O_LIFT) ? o : NULL;
}

typedef struct {
    Rgb albedo;                         /* lit colour, 0..1 */
    Rgb glow;                           /* light of its own, 0..255 */
    float spec;                         /* shininess (0: matte) */
} Material;

/* colour ring by kind on top of an object's base */
static Rgb kind_ring_colour(const Obj *o)
{
    switch (o->kind) {
    case O_MIRROR: return rgb(0.85f, 0.92f, 1.0f);
    case O_SPLIT: return rgb(0.35f, 0.90f, 1.0f);
    case O_PRISM: return rgb(1.0f, 1.0f, 1.0f);
    case O_EMIT: return rgb(1.0f, 0.82f, 0.35f);
    /* filters, crystals: their own colour (unlit crystals paler) */
    default: {
        float k = (o->kind == O_CRYSTAL || o->kind == O_SENSOR) && !o->lit ? 0.55f : 1.0f;
        return rgb(o->col[0] * k + 0.08f, o->col[1] * k + 0.08f, o->col[2] * k + 0.08f);
    }
    }
}

/* the base every object stands on: copper when it can be moved; a glowing ring by kind on its top face */
static Material base_material(const Frame *F, const Obj *o, float px, float pz, float ny, float t)
{
    Material m = { rgb(0.24f, 0.25f, 0.30f), rgb(0, 0, 0), 0 };
    if (o->movable) m = (Material){ rgb(0.58f, 0.38f, 0.22f), rgb(0, 0, 0), 0.3f };
    if (ny > 0.7f) {
        float c = band(sqrtf(px * px + pz * pz), 0.30f, 0.40f, t * F->pix);
        Rgb q = kind_ring_colour(o);
        m.albedo = rgb_mix(m.albedo, q, c);
        m.glow = rgb_scale(q, 70 * c);
    }
    return m;
}

/* material mat of object o at local point (px, py, pz) with normal (nx, ny, nz), in cell (x, z), t along the ray */
static Material object_material(const Frame *F, const Obj *o, int mat, int x, int z,
                                float px, float py, float pz, float nx, float ny, float nz, float t)
{
    Material m = { rgb(0.3f, 0.3f, 0.35f), rgb(0, 0, 0), 0 };
    switch (mat) {
    case M_BASE:
        return base_material(F, o, px, pz, ny, t);
    case M_FRAME:
        m = (Material){ rgb(0.80f, 0.58f, 0.30f), rgb(0, 0, 0), 0.5f };
        break;
    case M_SILVER:                                        /* mirror: bright silver */
        m = (Material){ rgb(0.88f, 0.93f, 1.0f), rgb(45, 48, 55), 1 };
        break;
    case M_GLASSY:                                        /* half mirror: sky blue */
        m = (Material){ rgb(0.40f, 0.88f, 1.0f), rgb(15, 50, 60), 0.7f };
        break;
    case M_PRISM: {                                       /* the hue turns around the prism */
        float a = atan2f(nz, nx);
        Rgb hue = rgb(0.78f + 0.22f * cosf(a), 0.78f + 0.22f * cosf(a + 2.1f), 0.82f + 0.18f * cosf(a + 4.2f));
        m = (Material){ hue, rgb(40, 40, 40), 0.8f };
        break;
    }
    case M_FILTER:
        m.albedo = rgb(o->col[0] * 0.8f, o->col[1] * 0.8f, o->col[2] * 0.9f);
        m.glow = rgb(o->col[0] * 90, o->col[1] * 90, o->col[2] * 110);
        break;
    case M_BODY:
        m.albedo = rgb(0.30f, 0.31f, 0.38f);
        break;
    case M_NOZZLE:
        m = (Material){ rgb(0, 0, 0), rgb(255, 250, 235), 0 };
        break;
    case M_GEM: {                                         /* crystal: flickers a little when lit */
        float k = o->lit ? 1.0f : 0.5f, flick = o->lit ? 0.85f + 0.15f * sinf((float)F->frame * 0.15f + (float)x) : 1;
        float em = o->lit ? 200 * flick : 45;
        m.albedo = rgb(o->col[0] * k * 0.6f + 0.05f, o->col[1] * k * 0.6f + 0.05f, o->col[2] * k * 0.6f + 0.05f);
        m.glow = rgb(o->col[0] * em, o->col[1] * em, o->col[2] * em);
        m.spec = 0.6f;
        break;
    }
    /* sensor lens: dark glass when off, bright in its link colour when lit */
    case M_EYE:
        if (o->lit) {
            m.albedo = rgb(o->col[0] * 0.6f + 0.3f, o->col[1] * 0.6f + 0.3f, o->col[2] * 0.6f + 0.3f);
            m.glow = rgb(o->col[0] * 235, o->col[1] * 235, o->col[2] * 235);
        } else {
            m.albedo = rgb(0.10f, 0.20f, 0.22f);
            m.glow = rgb(10, 28, 30);
        }
        m.spec = 0.9f;
        break;
    case M_RING:                                          /* portal ring */
        m = (Material){ rgb(0.62f, 0.30f, 0.95f), rgb(110, 40, 170), 0.5f };
        break;
    case M_CORE: {                                        /* portal core: pulsing */
        float fl = 0.85f + 0.15f * sinf((float)F->frame * 0.2f + (float)z);
        m = (Material){ rgb(0, 0, 0), rgb(235 * fl, 175 * fl, 255 * fl), 0 };
        break;
    }
    /* glass tube; its core glows with the light passing through */
    case M_LIFT:
        m.albedo = rgb(0.30f, 0.48f, 0.58f);
        m.glow = rgb(18 + 210 * fminf(o->got[0], 1), 28 + 210 * fminf(o->got[1], 1), 34 + 210 * fminf(o->got[2], 1));
        m.spec = 0.7f;
        break;
    case M_CRATE: {                                       /* wood grain: faint stripes along the height */
        float k = 0.88f + 0.12f * sinf(py * 55 + (float)(x * 3 + z));
        m.albedo = rgb(0.62f * k, 0.42f * k, 0.24f * k);
        break;
    }
    }
    return m;
}

/* sphere-trace object o (centred at (cx, cz)) from t to texit; 1 and *thit, *mat on a hit */
static int sphere_trace(const Ray *r, const Obj *o, float cx, float cz, float t, float texit, float *thit, int *mat)
{
    for (int k = 0; k < 48 && t < texit; k++) {
        float d = obj_sdf(o, r->ox + r->dx * t - cx, r->oy + r->dy * t - 1, r->oz + r->dz * t - cz, mat);
        if (d < 0.004f) {
            *thit = t;
            return 1;
        }
        t += fmaxf(d, 0.004f);
    }
    return 0;
}

/* surface normal of object o at local point p (gradient of its distance function) */
static void object_normal(const Obj *o, float px, float py, float pz, float *nx, float *ny, float *nz)
{
    const float e = 0.01f;
    int m;
    *nx = obj_sdf(o, px + e, py, pz, &m) - obj_sdf(o, px - e, py, pz, &m);
    *ny = obj_sdf(o, px, py + e, pz, &m) - obj_sdf(o, px, py - e, pz, &m);
    *nz = obj_sdf(o, px, py, pz + e, &m) - obj_sdf(o, px, py, pz - e, &m);
    float len = sqrtf(*nx * *nx + *ny * *ny + *nz * *nz) + 1e-9f;
    *nx /= len;
    *ny /= len;
    *nz /= len;
}

/* trace the object in the current cell; on a hit light it, add it and return 1 with *thit */
static int shade_object(const Frame *F, const Ray *r, const Obj *o, const Walk *w, Acc *acc, float *thit)
{
    float cx = (float)w->x + 0.5f, cz = (float)w->z + 0.5f, t;
    int mat = 0;
    if (!sphere_trace(r, o, cx, cz, w->tcell, walk_exit(w), &t, &mat)) return 0;

    float px = r->ox + r->dx * t - cx, py = r->oy + r->dy * t - 1, pz = r->oz + r->dz * t - cz, nx, ny, nz;
    object_normal(o, px, py, pz, &nx, &ny, &nz);
    Material m = object_material(F, o, mat, w->x, w->z, px, py, pz, nx, ny, nz, t);

    float lr, lg, lb;
    surface_light(px + cx + nx * 0.02f, py + 1 + ny * 0.02f, pz + cz + nz * 0.02f, nx, ny, nz, &lr, &lg, &lb);
    if (m.spec > 0) {                                     /* shiny materials take less of the beams' colour */
        float mean = (lr + lg + lb) / 3;
        lr = fminf(0.5f * lr + 0.5f * mean, 1.15f);
        lg = fminf(0.5f * lg + 0.5f * mean, 1.15f);
        lb = fminf(0.5f * lb + 0.5f * mean, 1.15f);
    }
    float cr = m.albedo.r * lr * 255 + m.glow.r;
    float cg = m.albedo.g * lg * 255 + m.glow.g;
    float cb = m.albedo.b * lb * 255 + m.glow.b;
    if (m.spec > 0) {                                     /* specular highlight from the light above */
        float hx = 0.35f - r->dx, hy = 0.85f - r->dy, hz = 0.4f - r->dz;   /* half vector between light and eye */
        float hl = sqrtf(hx * hx + hy * hy + hz * hz);
        float s = powf(fmaxf(0, (nx * hx + ny * hy + nz * hz) / hl), 24) * 200 * m.spec;
        cr += s;
        cg += s;
        cb += s;
    }
    layer(acc, cr, cg, cb, 1);
    *thit = t;
    return 1;
}

/* ---------- the whole ray ---------- */

/* walk the cells until something opaque, adding layers to acc. Returns its distance (NO_HIT: none) and its id */
static float march(const Frame *F, const Ray *r, Acc *acc, uint16_t *id)
{
    float t0, t1;
    room_span(r, &t0, &t1);
    if (t1 <= t0) return NO_HIT;
    BodyHit body = nearest_body(r);
    Walk w;
    walk_start(&w, r, t0);
    for (int step = 0; step < 120; step++) {
        if (body.t < walk_exit(&w)) {                     /* a player body before this cell ends */
            shade_body(r, &body, acc);
            *id = (uint16_t)(99 - body.who);
            return body.t;
        }
        int b = visible_block(F, &w);
        if (is_opaque(b)) {
            *id = shade_block(F, r, &w, b, acc);
            return w.tcell;
        }
        if (b == B_GLASS) shade_glass(F, r, w.tcell, acc);
        const Obj *o = object_in_cell(w.x, w.y, w.z);
        float t;
        if (o && shade_object(F, r, o, &w, acc, &t)) {
            *id = (uint16_t)(100 + s_world->objat[w.z][w.x]);
            return t;
        }
        if (!walk_next(&w)) break;
    }
    return NO_HIT;
}

/* the dark outside of the temple behind anything see-through; in first person a faint haze with distance */
static void add_background(const Frame *F, const Ray *r, float thit, Acc *acc)
{
    float k = clampf(0.5f + r->dy * 0.6f, 0, 1);
    float br = 10 + 10 * k, bg = 11 + 11 * k, bb = 18 + 18 * k;
    if (acc->T > 0.001f) layer(acc, br, bg, bb, 1);
    if (F->fp && thit < 1e8f) {
        float f = fminf(fmaxf((thit - 5) / 28, 0), 0.28f);
        acc->r = mixf(acc->r, br, f);
        acc->g = mixf(acc->g, bg, f);
        acc->b = mixf(acc->b, bb, f);
    }
}

/* beams glow brighter the closer they pass the ray; the parts behind thit are hidden */
static void add_beams(const Frame *F, const Ray *r, float thit, Acc *acc)
{
    float tm = thit < 1e8f ? thit : 200;
    /* Cheap rejection before the exact distance: the distance between the two infinite lines is never larger
     * than the distance between the segments, and the glow radius below is at most rmax (tc <= tm).
     * A segment whose line is farther than rmax (plus a margin for rounding) would be skipped anyway,
     * so the picture is unchanged; this roughly halves the frame time with several beams. */
    float rmax = fmaxf(0.32f, 3 * fmaxf(0.10f, 1.3f * tm * F->pixl)) * 1.02f + 0.005f, rmax2 = rmax * rmax;
    for (int i = 0; i < s_nseg; i++) {
        const Seg *s = &s_seg[i];
        float lx = s->x1 - s->x0, lz = s->z1 - s->z0;                  /* n = ray x segment direction (segment y = 0) */
        float nx = r->dy * lz, ny = r->dz * lx - r->dx * lz, nz = -r->dy * lx;
        float wn = (r->ox - s->x0) * nx + (s_seg_oy[i] - BEAM_Y) * ny + (r->oz - s->z0) * nz;
        if (wn * wn > rmax2 * (nx * nx + ny * ny + nz * nz)) continue;
        float tc, d = ray_seg_dist(r->ox, s_seg_oy[i], r->oz, r->dx, r->dy, r->dz, tm, s, &tc);
        /* the core is at least a pixel wide and fades as much (far beams do not break up);
         * the halo stays narrow and faint (a wide one washes out objects near the beam) */
        float fw = tc * F->pixl, sc = fmaxf(0.045f, 0.6f * fw), sh = fmaxf(0.10f, 1.3f * fw);
        if (d > fmaxf(0.32f, 3 * sh)) continue;
        float core = expf(-(d * d) / (sc * sc)), halo = expf(-(d * d) / (sh * sh));
        float k = core * 1.4f * sqrtf(0.045f / sc) + halo * 0.28f * (0.10f / sh);
        acc->r += (s->r * 255 * 0.85f + core * 120) * k;
        acc->g += (s->g * 255 * 0.85f + core * 120) * k;
        acc->b += (s->b * 255 * 0.85f + core * 120) * k;
    }
}

/* colour of the pixel whose ray goes in direction (dx, dy, dz); also its view depth and id for the outline pass */
static uint32_t trace(const Frame *F, float dx, float dy, float dz, float *zdep, uint16_t *id)
{
    float inv = 1 / sqrtf(dx * dx + dy * dy + dz * dz);
    Ray r = { F->ox, F->oy, F->oz, dx * inv, dy * inv, dz * inv };
    Acc acc = { 0, 0, 0, 1 };
    *id = 0;
    float thit = march(F, &r, &acc, id);
    *zdep = thit < 1e8f ? thit * dot_view(F, &r) : NO_HIT;
    add_background(F, &r, thit, &acc);
    add_beams(F, &r, thit, &acc);
    return pack(acc.r, acc.g, acc.b);
}

void raycast_rows(int first, int step)
{
    const Frame *F = &g_fr;
    float aspect = F->aspect;
    for (int j = first; j < F->H; j += step) {
        float sy = (1 - 2 * ((float)j + 0.5f) / (float)F->H) * F->tanh * aspect;
        for (int i = 0; i < F->W; i++) {
            float sx = (2 * ((float)i + 0.5f) / (float)F->W - 1) * F->tanh;
            g_pix[j][i] = trace(F, F->fx + F->rx * sx + F->ux * sy, F->fy + F->ry * sx + F->uy * sy,
                                F->fz + F->rz * sx + F->uz * sy, &g_depth[j][i], &g_id[j][i]);
        }
    }
}

/* a ray through (fi, fj) in pixels (may be fractional) */
static uint32_t trace_at(const Frame *F, float fi, float fj)
{
    float aspect = F->aspect;
    float sy = (1 - 2 * fj / (float)F->H) * F->tanh * aspect, sx = (2 * fi / (float)F->W - 1) * F->tanh, zd;
    uint16_t id;
    float dx = F->fx + F->rx * sx + F->ux * sy;
    float dy = F->fy + F->ry * sx + F->uy * sy;
    float dz = F->fz + F->rz * sx + F->uz * sy;
    return trace(F, dx, dy, dz, &zd, &id);
}

/* edge pixel: object number differs from a neighbour, or depth differs a lot */
static int is_edge(int i, int j, int W, int H)
{
    static const int D[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
    uint16_t id = g_id[j][i];
    float z = g_depth[j][i];
    for (int k = 0; k < 4; k++) {
        int ii = i + D[k][0], jj = j + D[k][1];
        if (ii < 0 || jj < 0 || ii >= W || jj >= H) continue;
        float zn = g_depth[jj][ii];
        if (g_id[jj][ii] != id || zn > z * 1.04f || z > zn * 1.04f) return 1;
    }
    return 0;
}

void raycast_aa_rows(int first, int step)
{
    /* rotated grid, 4 samples: different positions across both horizontal and vertical edges */
    static const float OFS[4][2] = { { 0.375f, 0.125f }, { 0.875f, 0.375f }, { 0.625f, 0.875f }, { 0.125f, 0.625f } };
    const Frame *F = &g_fr;
    uint32_t row[PIX_W];
    for (int j = first; j < F->H; j += step) {
        int any = 0;
        for (int i = 0; i < F->W; i++) {
            row[i] = g_pix[j][i];
            if (!is_edge(i, j, F->W, F->H)) continue;
            unsigned r = 0, g = 0, b = 0;
            for (int k = 0; k < 4; k++) {
                uint32_t c = trace_at(F, (float)i + OFS[k][0], (float)j + OFS[k][1]);
                r += c >> 16 & 255; g += c >> 8 & 255; b += c & 255;
            }
            row[i] = (r / 4) << 16 | (g / 4) << 8 | b / 4;
            any = 1;
        }
        /* leave g_id and g_depth alone: other threads read them */
        if (any) memcpy(g_pix[j], row, sizeof row[0] * (size_t)F->W);
    }
}

/* ---------- object icon (the carried-object window) ---------- */

/* flat material colours for the icon: base colour and self-glow (0..255) */
static void icon_material(const Obj *o, int mat, float ny, float *r, float *g, float *b, float *e)
{
    *e = 0;
    switch (mat) {
    case M_BASE: *r = 0.58f; *g = 0.38f; *b = 0.22f; break;
    case M_FRAME: *r = 0.80f; *g = 0.58f; *b = 0.30f; break;
    case M_SILVER: *r = 0.88f; *g = 0.93f; *b = 1.00f; *e = 30; break;
    case M_GLASSY: *r = 0.40f; *g = 0.88f; *b = 1.00f; *e = 25; break;
    case M_PRISM: *r = 0.85f + 0.15f * ny; *g = 0.80f; *b = 0.95f - 0.15f * ny; *e = 35; break;
    case M_FILTER: *r = o->col[0] * 0.8f; *g = o->col[1] * 0.8f; *b = o->col[2] * 0.9f; *e = 60; break;
    case M_CRATE: *r = 0.62f; *g = 0.42f; *b = 0.24f; break;
    case M_LIFT: *r = 0.30f; *g = 0.48f; *b = 0.58f; *e = 40; break;
    case M_GEM:
        *r = o->col[0] * 0.6f + 0.1f;
        *g = o->col[1] * 0.6f + 0.1f;
        *b = o->col[2] * 0.6f + 0.1f;
        *e = 60;
        break;
    default: *r = 0.35f; *g = 0.36f; *b = 0.42f; break;
    }
}

/*
 * Draw one object alone into g_pix (x0, y0, w x h), seen from the direction yaw (the player's view, so a
 * mirror shows the angle it has in the room). Sphere tracing of the same shapes the room uses.
 * Called on the main thread after renderer_draw, while the workers wait.
 */
void raycast_icon(const World *world, int obj, int x0, int y0, int w, int h, float paspect, float yaw)
{
    if (obj < 0 || obj >= world->nobj || w < 4 || h < 4) return;
    const Obj *o = &world->obj[obj];
    float tall = o->kind == O_LIFT ? 1.75f : 1.0f;              /* lifts reach the high beam */
    float pitch = -0.42f;                                 /* looking a little down on it */
    float cyw = cosf(yaw), syw = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
    float fx = syw * cp, fy = sp, fz = cyw * cp;          /* camera forward */
    float rx = cyw, rz = -syw;                            /* right (level) */
    float ux = -syw * sp, uy = cp, uz = -cyw * sp;        /* up */
    float dist = 2.1f * tall;                             /* back far enough to see it whole */
    float ox = -fx * dist, oy = 0.5f * tall - fy * dist, oz = -fz * dist;
    float tanh = 0.42f, aspect = (float)h / (float)w * (paspect > 0 ? paspect : 1);
    float lx = 0.38f, ly = 0.80f, lz = 0.46f;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            float sx = (2 * ((float)i + 0.5f) / (float)w - 1) * tanh;
            float sy = (1 - 2 * ((float)j + 0.5f) / (float)h) * tanh * aspect;
            float dx = fx + rx * sx + ux * sy, dy = fy + uy * sy, dz = fz + rz * sx + uz * sy;
            float il = 1 / sqrtf(dx * dx + dy * dy + dz * dz);
            dx *= il; dy *= il; dz *= il;
            /* background: the panel colour, a little lighter at the bottom */
            float bgk = (float)j / (float)h;
            uint32_t col = pack(22 + 8 * bgk, 26 + 8 * bgk, 33 + 10 * bgk);
            float t = 0.3f;
            int mat = 0, hit = 0;
            for (int k = 0; k < 80 && t < dist * 2.5f; k++) {
                float d = obj_sdf(o, ox + dx * t, oy + dy * t, oz + dz * t, &mat);
                if (d < 0.002f) { hit = 1; break; }
                t += fmaxf(d, 0.002f);
            }
            if (hit) {
                float px = ox + dx * t, py = oy + dy * t, pz = oz + dz * t, e = 0.01f;
                int m2;
                float nx = obj_sdf(o, px + e, py, pz, &m2) - obj_sdf(o, px - e, py, pz, &m2);
                float ny = obj_sdf(o, px, py + e, pz, &m2) - obj_sdf(o, px, py - e, pz, &m2);
                float nz = obj_sdf(o, px, py, pz + e, &m2) - obj_sdf(o, px, py, pz - e, &m2);
                float nl = sqrtf(nx * nx + ny * ny + nz * nz) + 1e-9f;
                nx /= nl; ny /= nl; nz /= nl;
                float ar, ag, ab, em;
                icon_material(o, mat, ny, &ar, &ag, &ab, &em);
                float diff = fmaxf(0, nx * lx + ny * ly + nz * lz), lit = 0.35f + 0.75f * diff;
                float hx = lx - dx, hy = ly - dy, hz = lz - dz;   /* half vector between light and eye */
                float hl = sqrtf(hx * hx + hy * hy + hz * hz);
                float spec = powf(fmaxf(0, (nx * hx + ny * hy + nz * hz) / hl), 20) * 120;
                /* soft edge light so it stands out */
                float rim = powf(1 - fabsf(nx * dx + ny * dy + nz * dz), 3) * 40;
                float extra = em + spec + rim;
                col = pack(ar * lit * 255 + extra, ag * lit * 255 + extra, ab * lit * 255 + extra);

            }
            g_pix[y0 + j][x0 + i] = col;
        }
}

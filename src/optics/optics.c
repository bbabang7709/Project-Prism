#include "optics/optics.h"

#include <math.h>
#include <string.h>
#include "world/world.h"

/* ---------- light simulation ---------- */

Seg g_seg[MAXSEG];
int g_nseg;

/* distance at which light counts as touching an object (matched to the shapes the renderer draws) */
#define MIRROR_HALF 0.36f   /* half width of a mirror panel (0.38 with its frame) */
#define PRISM_REACH 0.24f   /* light must pass this close to a prism's centre to hit it */
#define OBJ_REACH   0.30f   /* emitters, crystals, filters, sensors, portals */
#define BOX_HALF    0.30f   /* half width of a box: light stops at its surface */
#define MAX_HOP     8       /* how many portals one beam may pass (light bouncing between two portals) */

/* what one simulation pass works on */
typedef struct {
    World *w;                           /* the room; crystals, sensors and lifts record the light they get */
    const Body *bodies;                 /* player bodies that block (low) light */
    int nbody;
} Scene;

/* the other portal of the pair (NULL if none) */
static const Obj *other_portal(const World *w, const Obj *o)
{
    for (int i = 0; i < w->nobj; i++)
        if (w->obj[i].kind == O_PORTAL && &w->obj[i] != o && !w->obj[i].held) return &w->obj[i];
    return NULL;
}

static void rot2(float *dx, float *dz, float a)
{
    float c = cosf(a), s = sinf(a), x = *dx, z = *dz;
    *dx = x * c - z * s;
    *dz = x * s + z * c;
}

/* ---------- following one beam ---------- */

typedef struct {
    float x, z;                         /* where the beam is now */
    float dx, dz;                       /* direction (unit length) */
    float r, g, b;                      /* colour and strength */
    float sx, sz;                       /* where the current straight segment started */
    int cx, cz;                         /* current cell */
    float n;                            /* refractive index of the current cell: 1 air, 1.5 glass */
    int layer;                          /* height: 0 low, 1 high (light lifts switch it) */
    int hops;                           /* portals and lifts passed */
    int depth;                          /* how many splits led here */
    const Scene *scene;
} Beam;

/* the block the beam would run through in cell (x, z) at its height; outside the room counts as wall */
static int block_at(const Beam *b, int x, int z)
{
    if (x < 0 || z < 0 || x >= ROOM_W || z >= ROOM_D) return B_WALL;
    return b->scene->w->blk[1 + b->layer][z][x];
}

static int blocks_light(const Beam *b, int x, int z)
{
    int k = block_at(b, x, z);
    return k == B_WALL || k == B_DOOR || k == B_GATE;
}

/* refractive index in cell (x, z) at the beam's height: 1.5 in glass, 1 elsewhere */
static float index_at(const Beam *b, int x, int z) { return block_at(b, x, z) == B_GLASS ? 1.5f : 1.0f; }

/* where the beam leaves its cell */
typedef struct {
    float t;                            /* distance to the boundary */
    float bx, bz;                       /* the point on it */
    int axis;                           /* crosses an x boundary (0), a z boundary (1), or exactly a corner (2) */
    int step_x, step_z;                 /* +1 or -1 */
    int nx, nz;                         /* the cell beyond */
} Crossing;

/* the straight part from the segment start to (x, z) becomes a beam segment (output: g_seg) */
static void segment_to(const Beam *b, float x, float z)
{
    if (g_nseg >= MAXSEG || fabsf(x - b->sx) + fabsf(z - b->sz) <= 1e-4f) return;   /* full, or too short to see */
    g_seg[g_nseg++] = (Seg){ b->sx, b->sz, x, z, b->r, b->g, b->b, b->layer };
}

/* the beam goes on from (x, z): a new straight segment starts there */
static void restart_at(Beam *b, float x, float z)
{
    b->x = b->sx = x;
    b->z = b->sz = z;
}

/* distance along direction d from coordinate p to the edge of cell `cell` */
static float to_cell_edge(float p, int cell, float d)
{
    if (d > 1e-6f) return ((float)cell + 1 - p) / d;
    if (d < -1e-6f) return ((float)cell - p) / d;
    return 1e30f;
}

static Crossing next_crossing(const Beam *b)
{
    Crossing c;
    float tx = to_cell_edge(b->x, b->cx, b->dx), tz = to_cell_edge(b->z, b->cz, b->dz);
    /* a beam passing exactly through a cell corner (a diagonal beam) goes straight to the diagonal cell
     * instead of through a side cell, so it never clips an object or glass in a side cell at the corner */
    int corner = fabsf(tx - tz) < 1e-4f && tx < 1e29f;
    c.axis = corner ? 2 : tx < tz ? 0 : 1;
    c.t = c.axis == 1 ? tz : tx;
    c.step_x = b->dx > 0 ? 1 : -1;
    c.step_z = b->dz > 0 ? 1 : -1;
    c.nx = b->cx + (c.axis != 1 ? c.step_x : 0);
    c.nz = b->cz + (c.axis != 0 ? c.step_z : 0);
    if (corner) {
        c.bx = (float)(b->dx > 0 ? b->cx + 1 : b->cx);
        c.bz = (float)(b->dz > 0 ? b->cz + 1 : b->cz);
    } else {
        c.bx = b->x + b->dx * c.t;
        c.bz = b->z + b->dz * c.t;
    }
    return c;
}

/* distance along a ray from (x, z) in direction (dx, dz) to where it enters a body's circle (radius PLAYER_R), or -1 */
static float ray_hits_circle(float x, float z, float dx, float dz, const Body *body)
{
    float to_x = x - body->x;
    float to_z = z - body->z;
    float b = to_x * dx + to_z * dz;
    float c = to_x * to_x + to_z * to_z - PLAYER_R * PLAYER_R;
    float disc = b * b - c;
    if (c <= 0 || disc <= 0) return -1;                   /* starts inside the body, or misses it */
    float t = -b - sqrtf(disc);
    return t >= 0 ? t : -1;
}

/* the nearest body the beam runs into before distance tmax, or -1. High beams pass over heads */
static float body_in_the_way(const Beam *b, float tmax)
{
    if (b->layer) return -1;
    float nearest = -1;
    for (int i = 0; i < b->scene->nbody; i++) {
        float t = ray_hits_circle(b->x, b->z, b->dx, b->dz, &b->scene->bodies[i]);
        if (t >= 0 && t <= tmax && (nearest < 0 || t < nearest)) nearest = t;
    }
    return nearest;
}

/* a wall, door or gate beyond the crossing, or the gap between two wall corners */
static int crossing_blocked(const Beam *b, const Crossing *c)
{
    if (blocks_light(b, c->nx, c->nz)) return 1;
    return c->axis == 2 && blocks_light(b, b->cx + c->step_x, b->cz) && blocks_light(b, b->cx, b->cz + c->step_z);
}

/* into or out of glass (index n2) at the crossing: Snell's law, or total internal reflection past the
 * critical angle. Returns 1 when it reflected (the beam stays in its cell) */
static int cross_glass_boundary(Beam *b, const Crossing *c, float n2)
{
    /* the face's normal, pointing back against the beam; a corner counts as a diagonal face */
    float ux = c->axis != 1 ? (b->dx > 0 ? -1.f : 1.f) : 0;
    float uz = c->axis != 0 ? (b->dz > 0 ? -1.f : 1.f) : 0;
    if (c->axis == 2) {
        ux *= 0.70710678f;
        uz *= 0.70710678f;
    }
    float eta = b->n / n2, cosi = -(b->dx * ux + b->dz * uz), k = 1 - eta * eta * (1 - cosi * cosi);
    segment_to(b, c->bx, c->bz);
    b->sx = c->bx;
    b->sz = c->bz;
    if (k < 0) {                                          /* total internal reflection: r = d - 2(d.n)n */
        b->dx += 2 * cosi * ux;
        b->dz += 2 * cosi * uz;
        b->x = c->bx - ux * 1e-4f;
        b->z = c->bz - uz * 1e-4f;
        return 1;
    }
    float ndx = eta * b->dx + (eta * cosi - sqrtf(k)) * ux, ndz = eta * b->dz + (eta * cosi - sqrtf(k)) * uz;
    float len = sqrtf(ndx * ndx + ndz * ndz);
    b->dx = ndx / len;
    b->dz = ndz / len;
    b->n = n2;
    b->r *= 0.96f;                                        /* a little light is lost at each glass face */
    b->g *= 0.96f;
    b->b *= 0.96f;
    return 0;
}

/* ---------- what the beam meets in a cell ---------- */

enum { GO_ON, STOP };

/* a box, sensor, portal or lift in the cell (b->cx, b->cz) */
static int meet_device(Beam *b, Obj *o)
{
    float ccx = (float)b->cx + 0.5f, ccz = (float)b->cz + 0.5f;
    /* box: stops at the first point of its square outline (slab method) */
    if (o->kind == O_BOX) {
        float lo = 0, hi = 1e30f, p[2] = { b->x, b->z }, d[2] = { b->dx, b->dz }, c[2] = { ccx, ccz };
        for (int k = 0; k < 2; k++) {
            if (fabsf(d[k]) < 1e-6f) {
                if (fabsf(p[k] - c[k]) > BOX_HALF) return GO_ON;
                continue;
            }
            float t1 = (c[k] - BOX_HALF - p[k]) / d[k], t2 = (c[k] + BOX_HALF - p[k]) / d[k];
            lo = fmaxf(lo, fminf(t1, t2));
            hi = fminf(hi, fmaxf(t1, t2));
        }
        if (lo > hi) return GO_ON;                        /* misses the box corner */
        segment_to(b, b->x + b->dx * lo, b->z + b->dz * lo);
        return STOP;
    }

    float tq = fmaxf((ccx - b->x) * b->dx + (ccz - b->z) * b->dz, 0);   /* the point closest to the cell centre */
    float qx = b->x + b->dx * tq, qz = b->z + b->dz * tq;
    if ((qx - ccx) * (qx - ccx) + (qz - ccz) * (qz - ccz) > OBJ_REACH * OBJ_REACH) return GO_ON;
    segment_to(b, qx, qz);

    if (o->kind == O_SENSOR) {
        o->got[0] += b->r;
        o->got[1] += b->g;
        o->got[2] += b->b;
        return STOP;
    }
    if (o->kind == O_LIFT) {                              /* same point and direction, the other height */
        o->got[0] += b->r;                                /* the renderer lights the tube's core with this */
        o->got[1] += b->g;
        o->got[2] += b->b;
        if (++b->hops > MAX_HOP) return STOP;
        b->layer ^= 1;
        restart_at(b, qx, qz);
        b->n = 1.0f;
        return GO_ON;
    }
    /* portal: go on from the same relative point of the paired portal, in the same direction */
    const Obj *to = other_portal(b->scene->w, o);
    if (!to || ++b->hops > MAX_HOP) return STOP;
    restart_at(b, (float)to->x + 0.5f + (qx - ccx), (float)to->z + 0.5f + (qz - ccz));
    b->cx = to->x;
    b->cz = to->z;
    b->n = 1.0f;
    return GO_ON;
}

/* where the beam meets a mirror's plane (through the cell centre) inside this cell and within the panel;
 * 0 if it misses */
static int mirror_contact(const Beam *b, const Obj *o, float *qx, float *qz)
{
    float ccx = (float)b->cx + 0.5f, ccz = (float)b->cz + 0.5f;
    float a = (float)o->rot * PI / 8, mx = cosf(a), mz = sinf(a);   /* along the panel */
    float dn = b->dx * -mz + b->dz * mx;
    if (fabsf(dn) < 1e-3f) return 0;                      /* parallel to the panel: passes by */
    float t = ((ccx - b->x) * -mz + (ccz - b->z) * mx) / dn;
    float px = b->x + b->dx * t, pz = b->z + b->dz * t;
    float leave = fminf(to_cell_edge(b->x, b->cx, b->dx), to_cell_edge(b->z, b->cz, b->dz));
    if (t < 0 || t > leave || fabsf((px - ccx) * mx + (pz - ccz) * mz) > MIRROR_HALF) return 0;
    *qx = px;
    *qz = pz;
    return 1;
}

/* where the beam passes closest to the object's centre, if close enough to touch it; 0 if it grazes past */
static int centre_contact(const Beam *b, const Obj *o, float *qx, float *qz)
{
    float ccx = (float)b->cx + 0.5f, ccz = (float)b->cz + 0.5f;
    float t = fmaxf((ccx - b->x) * b->dx + (ccz - b->z) * b->dz, 0);
    *qx = b->x + b->dx * t;
    *qz = b->z + b->dz * t;
    float miss = sqrtf((*qx - ccx) * (*qx - ccx) + (*qz - ccz) * (*qz - ccz));
    return miss <= (o->kind == O_PRISM ? PRISM_REACH : OBJ_REACH);
}

static void beam(const Beam *from, float x, float z, float dx, float dz, float r, float g, float b);

/* mirror: reflect (r = d - 2(d.n)n). Half mirror: half reflects as a new beam, half goes on */
static void meet_mirror(Beam *b, const Obj *o, float qx, float qz)
{
    float a = (float)o->rot * PI / 8;
    float nnx = -sinf(a), nnz = cosf(a);                  /* the panel's normal */
    float dn = b->dx * nnx + b->dz * nnz;
    float rdx = b->dx - 2 * dn * nnx, rdz = b->dz - 2 * dn * nnz;
    segment_to(b, qx, qz);
    if (o->kind == O_SPLIT) {
        beam(b, qx, qz, rdx, rdz, b->r * 0.5f, b->g * 0.5f, b->b * 0.5f);
        b->r *= 0.5f;
        b->g *= 0.5f;
        b->b *= 0.5f;
    } else {
        b->dx = rdx;
        b->dz = rdz;
    }
    restart_at(b, qx, qz);
}

/* prism: red bends 45 degrees left and blue 45 degrees right as new beams; green goes on. STOP if no green */
static int meet_prism(Beam *b, float qx, float qz)
{
    segment_to(b, qx, qz);
    if (b->r > 0.02f) {
        float ex = b->dx, ez = b->dz;
        rot2(&ex, &ez, PI / 4);
        beam(b, qx, qz, ex, ez, b->r, 0, 0);
    }
    if (b->b > 0.02f) {
        float ex = b->dx, ez = b->dz;
        rot2(&ex, &ez, -PI / 4);
        beam(b, qx, qz, ex, ez, 0, 0, b->b);
    }
    if (b->g <= 0.02f) return STOP;
    b->r = b->b = 0;
    restart_at(b, qx, qz);
    return GO_ON;
}

/* an emitter, crystal, filter, mirror, half mirror or prism in the cell */
static int meet_optic(Beam *b, Obj *o)
{
    float qx, qz;
    int flat = o->kind == O_MIRROR || o->kind == O_SPLIT;
    int touches = flat ? mirror_contact(b, o, &qx, &qz) : centre_contact(b, o, &qx, &qz);
    if (!touches) return GO_ON;
    switch (o->kind) {
    case O_EMIT:                                          /* another emitter's body stops it */
        segment_to(b, qx, qz);
        return STOP;
    case O_CRYSTAL:
        segment_to(b, qx, qz);
        o->got[0] += b->r;
        o->got[1] += b->g;
        o->got[2] += b->b;
        return STOP;
    case O_FILTER:                                        /* only its own colour goes on */
        segment_to(b, qx, qz);
        b->r *= o->col[0];
        b->g *= o->col[1];
        b->b *= o->col[2];
        if (b->r + b->g + b->b < 0.05f) return STOP;
        restart_at(b, qx, qz);
        return GO_ON;
    case O_MIRROR:
    case O_SPLIT:
        meet_mirror(b, o, qx, qz);
        return GO_ON;
    case O_PRISM:
        return meet_prism(b, qx, qz);
    }
    return GO_ON;
}

static int meet_object(Beam *b, Obj *o)
{
    if (b->layer && o->kind != O_LIFT) return GO_ON;      /* high beams pass over every object but lifts */
    if (o->kind >= O_SENSOR) return meet_device(b, o);   /* sensors, portals, boxes, lifts */
    return meet_optic(b, o);
}

/* Follow one beam cell by cell from (x, z); recurse only where it splits.
 * from: the beam it comes from (its scene and height); this one is a split deeper */
static void beam(const Beam *from, float x, float z, float dx, float dz, float r, float g, float b)
{
    int depth = from->depth + 1;
    if (depth > 28 || r + g + b < 0.05f || g_nseg >= MAXSEG) return;
    Beam bm = { x, z, dx, dz, r, g, b, x, z, (int)floorf(x), (int)floorf(z), 1.0f, from->layer, 0, depth, from->scene };
    bm.n = index_at(&bm, bm.cx, bm.cz);
    World *w = bm.scene->w;

    for (int step = 0; step < 400; step++) {
        Crossing c = next_crossing(&bm);
        float body = body_in_the_way(&bm, c.t);
        if (body >= 0) {                                  /* a player's body takes the light */
            segment_to(&bm, bm.x + bm.dx * body, bm.z + bm.dz * body);
            return;
        }
        if (crossing_blocked(&bm, &c)) {
            segment_to(&bm, c.bx, c.bz);
            return;
        }
        float n2 = index_at(&bm, c.nx, c.nz);
        if (n2 != bm.n && cross_glass_boundary(&bm, &c, n2)) continue;   /* reflected inside the glass */

        bm.x = c.bx;
        bm.z = c.bz;
        bm.cx = c.nx;
        bm.cz = c.nz;
        int oi = w->objat[bm.cz][bm.cx];
        if (oi && meet_object(&bm, &w->obj[oi - 1]) == STOP) return;
    }
    segment_to(&bm, bm.x, bm.z);
}

static int crystal_ok(const Obj *o)
{
    for (int k = 0; k < 3; k++) {
        if (o->col[k] > 0 && o->got[k] < 0.3f) return 0;
        if (o->col[k] == 0 && o->got[k] > 0.15f) return 0;
    }
    return 1;
}

int optics_simulate(World *w, const Body *bodies, int nbody)
{
    Scene scene = { w, bodies, nbody < 0 ? 0 : nbody };
    g_nseg = 0;
    for (int i = 0; i < w->nobj; i++) memset(w->obj[i].got, 0, sizeof w->obj[i].got);
    for (int i = 0; i < w->nobj; i++) {
        const Obj *o = &w->obj[i];
        if (o->kind != O_EMIT) continue;
        Beam source = { .layer = 0, .depth = -1, .scene = &scene };   /* emitters shoot low beams */
        float dx = cosf((float)o->rot * PI / 4), dz = sinf((float)o->rot * PI / 4);
        float x = (float)o->x + 0.5f + dx * 0.3f, z = (float)o->z + 0.5f + dz * 0.3f;   /* from the nozzle */
        beam(&source, x, z, dx, dz, o->col[0], o->col[1], o->col[2]);
    }
    int all = 1, n = 0;
    for (int i = 0; i < w->nobj; i++) {
        Obj *o = &w->obj[i];
        if (o->kind == O_SENSOR) o->lit = o->got[0] + o->got[1] + o->got[2] > 0.3f;
        if (o->kind != O_CRYSTAL) continue;
        o->lit = crystal_ok(o);
        all &= o->lit;
        n++;
    }
    return n > 0 && all;
}

int optics_count_lit(const World *w, int *total)
{
    int n = 0, t = 0;
    for (int i = 0; i < w->nobj; i++) {
        if (w->obj[i].kind != O_CRYSTAL) continue;
        t++;
        n += w->obj[i].lit;
    }
    *total = t;
    return n;
}

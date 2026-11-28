/*
 * Data passed between modules.
 *
 * Seg:  a light beam segment, made by the light simulation (optics) and drawn by the renderer.
 *       Every segment is at height BEAM_Y and runs (x0, z0) -> (x1, z1) with colour (r, g, b).
 *       The renderer needs only this struct, not the optics internals.
 * Body: a player body (a cylinder of radius PLAYER_R). Blocks light; drawn by the renderer.
 *       who = player number (colour).
 *       y is the jump height above the floor; only the renderer uses it
 *       (a jumping body still blocks the beam height, so optics ignore it).
 */
#ifndef PRISM_COMMON_TYPES_H
#define PRISM_COMMON_TYPES_H

/* layer 0: low beam at BEAM_Y, 1: high beam at BEAM_Y + LAYER_DY */
typedef struct { float x0, z0, x1, z1, r, g, b; int layer; } Seg;
typedef struct { float x, z; int who; float y; } Body;

#define BODY_GUIDE 2                    /* Body.who of the hint guide (drawn only, never blocks light) */

#endif

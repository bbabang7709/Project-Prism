/*
 * Light simulation: follows each beam from its emitter cell by cell and handles
 * mirror reflection, half-mirror splitting, prism dispersion, glass refraction (Snell's law, total internal
 * reflection), colour filters, portals (continue from the paired portal), boxes (stop) and sensors (record light).
 *
 * Input   the room (World: blocks, objects) and the bodies that block light (radius PLAYER_R)
 * Output  g_seg / g_nseg      beam segments (drawn by the renderer)
 *         obj[i].got, .lit    in the world: light received by crystals and sensors, and whether they are lit
 *         return value        whether every crystal is lit
 *
 * It never changes world blocks. Opening and closing doors is up to the caller (the game).
 * Door blocks stop light, so the next result depends on the doors changed in between.
 */
#ifndef PRISM_OPTICS_H
#define PRISM_OPTICS_H

#include "common/config.h"
#include "common/types.h"
#include "world/world.h"

extern Seg g_seg[MAXSEG];                /* read-only (only optics writes them) */
extern int g_nseg;

/* recompute all light in w. bodies are the player bodies that block light */
int optics_simulate(World *w, const Body *bodies, int nbody);

/* returns the number of lit crystals in w and stores the total number in *total */
int optics_count_lit(const World *w, int *total);

#endif
